"""Checks the board's trusted roots against Mozilla's trusted list (Python's certifi),
and prints each one's SHA-256 fingerprint to compare with the authority's own published one.

    python tools/check_roots.py
"""
import hashlib
import re
import ssl
from pathlib import Path

import certifi

HEADER = Path(__file__).resolve().parent.parent / "firmware" / "include" / "root_certs.h"
BLOCK = r"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----"

# the header stores each line of the certificates as a C string like "MIIC...\n",
# so pull those back out and join them into plain PEM text
pem = "\n".join(re.findall(r'"(.*?)\\n"', HEADER.read_text()))

trusted = {ssl.PEM_cert_to_DER_cert(b) for b in re.findall(BLOCK, open(certifi.where()).read(), re.S)}

for block in re.findall(BLOCK, pem, re.S):
    der = ssl.PEM_cert_to_DER_cert(block)  # the certificate's exact bytes
    fingerprint = hashlib.sha256(der).hexdigest().upper()
    print(fingerprint, "| in the trusted list:", der in trusted)