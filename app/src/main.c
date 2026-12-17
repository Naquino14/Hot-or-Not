#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/icmp.h>
#include <string.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/sys/reboot.h>

#include <conn_mgr.h>

#include "smtp_client.h"
#include "hon_sntp.h"
#include "tls/hon_tls.h"

LOG_MODULE_REGISTER(main);

// get am2320 device
#define TANDH_NODE DT_ALIAS(tandh)
const struct device* dev_tandh = DEVICE_DT_GET(TANDH_NODE);

// ping callback
static volatile bool ping_done;
static volatile bool inet_ok;

void ping_cb(int code) {
    ping_done = true;

    if (code == 0) {
        LOG_INF("Ping successful!");
        inet_ok = true;
    } else {
        LOG_ERR("Ping failed with code %d", code);
    }
}


#define MAX_IP_STR 16
#define DNS_QUERY_TIMEOUT_MS 12000
#define DNS_QUERY_MAX_RETRIES 5

#define SNTP_QUERY_TIMEOUT_MS 6000
#define SNTP_QUERY_MAX_RETRIES 3

#define WIFI_CONNECT_TIMEOUT_MS 24000
#define WIFI_CONNECT_MAX_RETRIES 3

static bool dns_query_ok = false;
static char found_ip[MAX_IP_STR];
void query_cb(char* resolved_ip) {
    if (!dns_query_ok) {
        int len = strnlen(resolved_ip, MAX_IP_STR - 1);
        memcpy(found_ip, resolved_ip, len);
        found_ip[len] = '\0';
        LOG_INF("DNS Query successful! Resolved IP: %s", found_ip);
        dns_query_ok = true;
    } else
        LOG_WRN("Ignoring duplicate DNS response.");
}

#define SNTP_RESYNC_PERIOD K_HOURS(24)
static struct k_work_delayable sntp_resync_dwork;
static void sntp_resync_handler(struct k_work* work) {
    ARG_UNUSED(work);
    int ret = hon_sntp_get_time();
    if (ret < 0) 
        LOG_ERR("RESYNC FAILED: (%d)! TOO BAD!", ret);
        
    k_work_reschedule(&sntp_resync_dwork, SNTP_RESYNC_PERIOD);
}

int main(void) {
    k_msleep(500);
    LOG_INF("Hello, Carlson!");

    conn_mgr_init();

    // spin until connected
    int timeout_ms = WIFI_CONNECT_TIMEOUT_MS;
    int max_retries = WIFI_CONNECT_MAX_RETRIES;
    int attempt = 0;
    while (!conn_mgr_is_connected() && attempt < max_retries) {
        int ret = conn_mgr_connect();
        if (ret < 0)            
            LOG_WRN("Connection attempt failed with code %d", ret);

        LOG_INF("Waiting for connection... (attempt %d/%d)", attempt + 1, max_retries);
        k_msleep(timeout_ms / max_retries);
        attempt++;
    }

    if (!conn_mgr_is_connected()) {
        LOG_ERR("Could not connect to WiFi network after %d attempts, aborting tests and rebooting.", max_retries);
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return -1;
    }

    conn_mgr_enable_watchdog();

    // spin until we get dns resolution
    timeout_ms = DNS_QUERY_TIMEOUT_MS;
    max_retries = DNS_QUERY_MAX_RETRIES;
    attempt = 0; // reset attempt counter
    while (!dns_query_ok && attempt < max_retries) {
        LOG_INF("Performing DNS query of %s... (attempt %d/%d)", CONFIG_SMTP_SERVER, attempt + 1, max_retries);
        conn_mgr_dns_query(CONFIG_SMTP_SERVER, query_cb);
        k_msleep(timeout_ms / max_retries);
        attempt++;
    }
    if (!dns_query_ok) {
        LOG_ERR("Could not resolve IP for %s after %d attempts, aborting tests and rebooting.", CONFIG_SMTP_SERVER, max_retries);
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return -1;
    }

    // ping the resolved IP
    attempt = 0;
    while (!inet_ok && attempt < max_retries) {
        ping_done = false;

        LOG_INF("Pinging %s... (attempt %d/%d)",
                found_ip, attempt + 1, max_retries);

        int ret = conn_mgr_ping_host(found_ip, ping_cb);
        if (ret < 0) {
            LOG_ERR("Could not start ping: %d", ret);
            break;
        }

        int elapsed = 0;
        while (!ping_done && elapsed < timeout_ms) {
            k_msleep(100);
            elapsed += 100;
        }

        if (!ping_done) {
            LOG_WRN("Ping timed out waiting for callback, retrying...");
            ret = conn_mgr_ping_cancel();
            if (ret < 0 && ret != -ESTALE) 
                LOG_ERR("Could not cancel ping: %d", ret);
        }

        attempt++;
    }

    if (!inet_ok) {
        LOG_ERR("Could not ping host after %d attempts, aborting tests and rebooting.", max_retries);
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return -1;
    }

    // set smtp address
    smtp_set_server_ipaddr(found_ip, CONFIG_SMTP_SERVER);

    // get sntp address
    attempt = 0; // reset attempt counter
    dns_query_ok = false; // reset ok flag
    while (!dns_query_ok && attempt < max_retries) {
        LOG_INF("Performing DNS query of %s... (attempt %d/%d)", CONFIG_SNTP_SERVER, attempt + 1, max_retries);
        conn_mgr_dns_query(CONFIG_SNTP_SERVER, query_cb);
        k_msleep(timeout_ms / max_retries);
        attempt++;
    }
        if (!dns_query_ok) {
        LOG_ERR("Could not resolve IP for %s after %d attempts, aborting tests and rebooting.", CONFIG_SNTP_SERVER, max_retries);
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return -1;
    }

    hon_sntp_set_server_ipaddr(found_ip);

    // first time sntp sync

    attempt = 0;
    max_retries = SNTP_QUERY_MAX_RETRIES;
    LOG_INF("Waiting for first-time time sync...");
    
    bool synced = false;

    for (int attempt = 0; attempt < SNTP_QUERY_MAX_RETRIES; attempt++) {
        int ret = hon_sntp_get_time();
        if (ret < 0) {
            LOG_WRN("SNTP request failed: %d", ret);
            continue;
        }

        int elapsed = 0;
        while (!hon_sntp_ok() && elapsed < SNTP_QUERY_TIMEOUT_MS) {
            k_msleep(100);
            elapsed += 100;
        }

        if (hon_sntp_ok()) {
            synced = true;
            break;
        }

        hon_sntp_cancel();
    }

    if (!synced) {
        LOG_ERR("SNTP synchronization failed after %d attempts, rebooting",
                SNTP_QUERY_MAX_RETRIES);
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return -1;
    }

    // reschedule the SNTP resync work every 24 hr
    k_work_init_delayable(&sntp_resync_dwork, sntp_resync_handler);
    k_work_reschedule(&sntp_resync_dwork, SNTP_RESYNC_PERIOD);

    LOG_INF("Network tests OK, starting SMTP test");

    k_msleep(1000);

    int ret = hon_tls_init();
    if (ret < 0) {
        LOG_ERR("Failed to start TLS, rebooting");
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return 1;
    } else 
        LOG_INF("TLS Started");

    ret = smtp_client_hello_auth();
    if (ret < 0) {
        LOG_ERR("SMTP hello and auth failed, rebooting");
        k_msleep(1000);
        sys_reboot(SYS_REBOOT_COLD);
        return 1;
    }

    LOG_INF("SMTP tests OK");
    
    if (!device_is_ready(dev_tandh)) {
        LOG_ERR("Uh oh sensor no worky :(");
        return 1;
    } else {
        LOG_INF("Found temperature and humidity sensor!");
    }

    double temp_thresh = strtod(CONFIG_HON_TEMPERATURE_THRESHOLD, NULL);
    double humid_thresh = strtod(CONFIG_HON_RELATIVE_HUMIDITY_THRESHOLD, NULL);

    for (;;) {
        double temp = -1;
        double humid = -1;

        k_sleep(K_SECONDS(CONFIG_SENSOR_SAMPLE_RATE));

#if defined(CONFIG_SENSOR_READ_ALL_CHANNELS)
        ret = sensor_sample_fetch_chan(dev_tandh, SENSOR_CHAN_ALL);
        if (ret < 0) {
            LOG_ERR("Fetch all channels failed: %d", ret);
            continue;
        }
#else
        ret = sensor_sample_fetch_chan(dev_tandh, SENSOR_CHAN_AMBIENT_TEMP);
        if (ret < 0) {
            LOG_ERR("Get ambient temp failed: %d", ret);
            continue;
        }

        k_msleep(2000);

        ret = sensor_sample_fetch_chan(dev_tandh, SENSOR_CHAN_HUMIDITY);
        if (ret < 0) {
            LOG_ERR("Get humidity failed: %d", ret);
            continue;
        }
#endif

        k_msleep(1);

        struct sensor_value temp_val;
        ret = sensor_channel_get(dev_tandh, SENSOR_CHAN_AMBIENT_TEMP, &temp_val);
        if (ret < 0) {
            LOG_ERR("Get ambient temp failed: %d", ret); 
            continue;
        }
        temp = temp_val.val1 + temp_val.val2 / 10.0;

        struct sensor_value humid_val;
        ret = sensor_channel_get(dev_tandh, SENSOR_CHAN_HUMIDITY, &humid_val);
        if (ret < 0) {  
            LOG_ERR("Get humidity failed: %d", ret); 
            continue;
        }
        humid = humid_val.val1 + humid_val.val2 / 10.0;

        double temp_f = temp * 9 / 5 + 32;

        LOG_INF("Temperature: %.1f C (%.1f F), Humidity: %.1f %%", temp, temp_f, humid);

        bool temp_alarm = temp_f > temp_thresh;
        bool humid_alarm = humid > humid_thresh;

        if (temp_alarm || humid_alarm) {
            // prepare email
            LOG_WRN("ALARM! Temp alarm: %s | Humid alarm: %s", temp_alarm ? "true" : "false", humid_alarm ? "true" : "false");

            smtp_mail_t mail;
            mail.to = CONFIG_HON_ALERT_MAILTO;
            mail.subject = CONFIG_HON_ALERT_MAIL_SUBJECT;

            const char* body_format = "Hot Or Not Node %s detected a high %s at \"%s\"\r\nTemperature: %.1f C (%.1f F) | Humidity: %.1f %%\r\n";
            static char mail_body[256];
            int ret = snprintf(mail_body, sizeof(mail_body), body_format,
                CONFIG_HON_ALERT_NODENAME, 
                temp_alarm ? (humid_alarm ? "temperature and humidity" : "temperature") : "humidity", 
                CONFIG_HON_ALERT_LOCATION,
                temp, temp_f, humid);

            if (ret < 0) {
                LOG_ERR("MAIL BODY TOO LARGE: %d errno %d. FIX THIS BY INCREASING mail_body OR SHORTENING SOMETHING ELSE!!! NEED TO SHUTDOWN!!!", ret, errno);
                return -1;
            }

            mail.body = mail_body;

            ret = smtp_client_send(&mail);
            ret = 0;
            if (ret < 0) {
                LOG_ERR("Failed to send mail: %d. Start panicking!", ret);
                return -1;
            }

            // take a chill pill
            k_sleep(K_MINUTES(CONFIG_HON_ALERT_COOLDOWN));
        }
    }

    return 0;
}
