#!/usr/bin/env python
#
# modified ESP32 x509 certificate bundle generation utility to run with platformio
#
# Converts PEM and DER certificates to a custom bundle format which stores just the
# subject name and public key to reduce space
#
# The bundle will have the format: number of certificates; crt 1 subject name length; crt 1 public key length;
# crt 1 subject name; crt 1 public key; crt 2...
#
# SPDX-FileCopyrightText: 2018-2022 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

from __future__ import with_statement

from pathlib import Path
import os
import struct
import sys
import time
import warnings
import requests
from io import open

Import("env")

try:
    from cryptography import x509
    from cryptography.hazmat.backends import default_backend
    from cryptography.hazmat.primitives import serialization
    from cryptography.utils import CryptographyDeprecationWarning
except ImportError:
    env.Execute("$PYTHONEXE -m pip install cryptography")
    from cryptography import x509
    from cryptography.hazmat.backends import default_backend
    from cryptography.hazmat.primitives import serialization
    from cryptography.utils import CryptographyDeprecationWarning


# Common platform trust stores still contain serial-zero roots. ESP-IDF's
# bundle generator suppresses this narrowly while pyca retains parsing support:
# https://github.com/espressif/esp-idf/blob/master/components/mbedtls/esp_crt_bundle/gen_crt_bundle.py
# https://github.com/pyca/cryptography/issues/12948
warnings.filterwarnings(
    "ignore",
    message=(
        r"^Parsed a serial number which wasn't positive \(i.e., it was negative or zero\), "
        r"which is disallowed by RFC 5280\. "
        r"Loading this certificate will cause an exception in a future release of cryptography\.$"
    ),
    category=CryptographyDeprecationWarning,
)


ca_bundle_bin_file = 'x509_crt_bundle.bin'
adafruit_files = {'adafruit': 'roots-filtered.pem', 'adafruit-full': 'roots-full.pem'}
certs_dir = Path("./ssl_certs")
binary_dir = Path("./src/certs")

quiet = False

def download_cacert_bundle(source):
    # Keep the selected trust store. In particular, the small T-Beam images
    # need Adafruit's filtered list even if raw.githubusercontent.com is down.
    if source == "mozilla":
        primary = 'https://curl.se/ca/cacert.pem'
        alternate = primary
    else:
        filename = adafruit_files[source]
        primary = f'https://raw.githubusercontent.com/adafruit/certificates/main/data/{filename}'
        alternate = f'https://api.github.com/repos/adafruit/certificates/contents/data/{filename}?ref=main'

    # Parse each response in isolation. A partial download must never contribute
    # roots to a retry or pick up ssl_certs/cacert.pem from another profile.
    for attempt, url in enumerate((primary, alternate, primary), 1):
        headers = {'Accept': 'application/vnd.github.raw+json'} if url != primary else {}
        try:
            response = requests.get(url, headers=headers, timeout=(5, 15))
            if response.status_code != 200:
                raise InputError(f'HTTP {response.status_code}')
            bundle = CertificateBundle()
            bundle.add_from_pem(response.content.decode('utf-8'))
            status(f'Loaded {source} certificate bundle from {url}')
            return bundle
        except (requests.RequestException, InputError, ValueError) as exc:
            status(f'Certificate download {attempt}/3 failed for {url} ({exc})')
            if attempt == 3:
                raise InputError(f'Could not load {source} certificate bundle after 3 attempts: {exc}') from exc
            time.sleep(attempt)

def status(msg):
    """ Print status message to stderr """
    if not quiet:
        critical(msg)


def critical(msg):
    """ Print critical message to stderr """
    sys.stderr.write('SSL Cert Store: ')
    sys.stderr.write(msg)
    sys.stderr.write('\n')


class CertificateBundle:
    def __init__(self):
        self.certificates = []
        self.compressed_crts = []

        if os.path.isfile(ca_bundle_bin_file):
            os.remove(ca_bundle_bin_file)

    def add_from_path(self, crts_path):

        found = False
        for file_path in os.listdir(crts_path):
            found |= self.add_from_file(os.path.join(crts_path, file_path))

        if found is False:
            raise InputError('No valid x509 certificates found in %s' % crts_path)

    def add_from_file(self, file_path):
        try:
            if file_path.endswith('.pem'):
                status('Parsing certificates from %s' % file_path)
                with open(file_path, 'r', encoding='utf-8') as f:
                    crt_str = f.read()
                    self.add_from_pem(crt_str)
                    return True

            elif file_path.endswith('.der'):
                status('Parsing certificates from %s' % file_path)
                with open(file_path, 'rb') as f:
                    crt_str = f.read()
                    self.add_from_der(crt_str)
                    return True

        except ValueError:
            critical('Invalid certificate in %s' % file_path)
            raise InputError('Invalid certificate')

        return False

    def add_from_pem(self, crt_str):
        """ A single PEM file may have multiple certificates """

        crt = ''
        count = 0
        start = False

        for line in crt_str.splitlines():
            if line == '-----BEGIN CERTIFICATE-----':
                if start:
                    raise InputError('Incomplete certificate')
                crt = ''
                start = True
            if start:
                crt += line + '\n'
            if line == '-----END CERTIFICATE-----' and start:
                start = False
                self.certificates.append(x509.load_pem_x509_certificate(crt.encode(), default_backend()))
                count += 1
        if start:
            raise InputError('Incomplete certificate')
        if count == 0:
            raise InputError('No certificate found')

        status('Successfully added %d certificates' % count)

    def add_from_der(self, crt_str):
        self.certificates.append(x509.load_der_x509_certificate(crt_str, default_backend()))
        status('Successfully added 1 certificate')

    def create_bundle(self):
        # Sort certificates in order to do binary search when looking up certificates
        self.certificates = sorted(self.certificates, key=lambda cert: cert.subject.public_bytes(default_backend()))

        bundle = struct.pack('>H', len(self.certificates))

        for crt in self.certificates:
            """ Read the public key as DER format """
            pub_key = crt.public_key()
            pub_key_der = pub_key.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)

            """ Read the subject name as DER format """
            sub_name_der = crt.subject.public_bytes(default_backend())

            name_len = len(sub_name_der)
            key_len = len(pub_key_der)
            len_data = struct.pack('>HH', name_len, key_len)

            bundle += len_data
            bundle += sub_name_der
            bundle += pub_key_der

        return bundle

class InputError(RuntimeError):
    def __init__(self, e):
        super(InputError, self).__init__(e)


def main():

    # Portable observer presets pin their MQTT roots directly in
    # MQTTPresets.h. Keep only the GlobalSign root needed by the manifest and
    # firmware hosts so HTTPS pull OTA remains verified without carrying the
    # roughly 66 KB general-purpose bundle in the legacy app slot.
    if (
        "observer_mqtt" in env.subst("$PIOENV").lower()
        and os.environ.get("MESHCORE_ESP32_FULL_BUILD") != "1"
    ):
        bundle = CertificateBundle()
        bundle.add_from_file(os.path.join(certs_dir, "globalsign_root_ca_r1.pem"))
        os.makedirs(binary_dir, exist_ok=True)
        output_file = os.path.join(binary_dir, ca_bundle_bin_file)
        with open(output_file, 'wb') as f:
            f.write(bundle.create_bundle())
        status('Created portable-observer OTA certificate bundle')
        return

    try:
        cert_source = env.GetProjectOption("board_ssl_cert_source")
    except ValueError:
        critical('Invalid configuration option: use \'board_ssl_cert_source\' parameter in platformio.ini' )
        raise InputError('Invalid certificate')

    if cert_source == "mozilla" or cert_source in adafruit_files:
        bundle = download_cacert_bundle(cert_source)
    else:
        bundle = CertificateBundle()
        if cert_source == "folder":
            bundle.add_from_path(certs_dir)

    # Also include any extra .pem/.der files in the certs directory (excluding
    # the legacy cacert.pem download).  This allows adding root CAs that have
    # been removed from upstream trust stores but are still needed by ESP-IDF's
    # cert bundle verification (e.g. GlobalSign Root CA R1 for GTS cross-signs).
    if os.path.isdir(certs_dir):
        for file_name in sorted(os.listdir(certs_dir)):
            if file_name == 'cacert.pem':
                continue
            file_path = os.path.join(certs_dir, file_name)
            if os.path.isfile(file_path) and (file_name.endswith('.pem') or file_name.endswith('.der')):
                try:
                    bundle.add_from_file(file_path)
                    status('Added extra certificate from %s' % file_name)
                except Exception as e:
                    critical('Skipping %s: %s' % (file_name, str(e)))

    status('Successfully added %d certificates in total' % len(bundle.certificates))

    crt_bundle = bundle.create_bundle()

    # Ensure the directory exists, create it if necessary
    os.makedirs(binary_dir, exist_ok=True)

    output_file = os.path.join(binary_dir, ca_bundle_bin_file)

    with open(output_file, 'wb') as f:
        f.write(crt_bundle)

    status('Successfully created %s' % output_file)


try:
    main()
except InputError as e:
    print(e)
    sys.exit(2)
