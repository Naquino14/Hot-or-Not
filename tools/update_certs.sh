#! /usr/bin/bash
echo -e "This tool updates the certs compiled into firmware for use by HON nodes\nKeep Nodes Certs up to date by replacing them every 90 days!\n"
if [[ $# -ne 1 ]]; then
    echo "Usage: ./update_certs <url>"
    exit 1
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TLS_DIR="$SCRIPT_DIR/../app/src/tls"
mkdir -p "$TLS_DIR"

# openssl s_client -connect "$1:465" -servername "$1" < /dev/null | openssl x509 -outform PEM > "$TLS_DIR/$1.pem"

openssl s_client -showcerts -connect "$1:465" -servername "$1" </dev/null \
| awk '/BEGIN CERTIFICATE/{cert=""} /BEGIN CERTIFICATE/,/END CERTIFICATE/{cert = cert $0 ORS} END{if (cert) printf "%s", cert}' > "$TLS_DIR/$1.pem"

