# Getting started with development
First, follow the [Zephyr Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html).
Next, with the zephyrproject venv activated clone the repository, cd into a folder of your choice, and run the following (note it may take a while for the commands to finish executing):
- `west init -m git@github.com:naquino14/Hot-or-Not --mr master hot-or-not`
- `cd hot-or-not`
- `west update`
- `west blobs fetch hal_espressif`

Now you are good to go. Follow the configuration steps then plug in your board and run `make` to build.

Once the build is finished, run `make flash` to flsah the code and `make mon` to connect to the serial port (requires [minicom](https://salsa.debian.org/minicom-team/minicom)). 

# Configuration instructions
If configuring for the first time, run the following from the git folder:
- `cp app/secrets.template.conf app/secrets.template`
- `cp app/smtp.secrets.template.conf smtp.secrets.conf`

Then set all the variables as needed in `app/smtp.secrets.conf` (SMTP and other settings), `app/secrets.conf` (Connection Manager Settings), `app/hon.conf` (Hot-Or-Not Settings).

The CA certificate for the mail server will also need to be fetched. Luckily there is a script in tools for this. For example, if in `smtp.secrets.conf` "CONFIG_SMTP_CA_PEM_FILENAME" is set to "smtp.gmail.com" you can fetch the cert with:
`tools/update_certs.sh smtp.gmail.com`. This will download the cert and place it in the `app/src/tls` folder. 

# Other stuff
Flashing requires esptool. You may need to set an environment variable pointing to it if flashing fails. For example: `export ESPTOOL=~/mytools/esptool/esptool.py`. 
