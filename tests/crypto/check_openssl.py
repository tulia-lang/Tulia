#!/usr/bin/env python3
"""Lets std/crypto verify random signatures that the program openssl made.

Usage: tests/crypto/check_openssl.py <tulia> <folder for the files>

Every signature is checked as it is, and with one bit of it or of its message changed. The messages
and the changed bits follow from TULIA_TEST_KEY. The keys and signatures are new in each run, since
openssl takes no seed: what is judged wrongly is printed whole and stays in vectors.txt.
"""

import os
import pathlib
import random
import shutil
import subprocess
import sys

PROGRAM = pathlib.Path(__file__).resolve().parent / "verify_vectors.tul"
HASHES = ["sha256", "sha384", "sha512"]
# 2049 and 2055 bits: a PSS block that is a byte shorter than the modulus, and one that is not
RSA_KEYS = [(2048, 3), (2048, 65537), (2049, 65537), (2055, 65537), (3072, 65537), (4096, 65537)]
CURVES = [("P-256", "ecdsa_p256", 65), ("P-384", "ecdsa_p384", 97)]
SIGNATURES_PER_EC_KEY = 4


def openssl(*arguments: object) -> bytes:
    """Runs openssl and returns what it prints."""
    command = ["openssl", *map(str, arguments)]
    return subprocess.run(command, check=True, capture_output=True).stdout


def flip_bit(data: bytes, rng: random.Random) -> bytes:
    """Returns `data` with one bit changed."""
    out = bytearray(data)
    out[rng.randrange(len(out))] ^= 1 << rng.randrange(8)
    return bytes(out)


def signed_tests(
    folder: pathlib.Path, key: pathlib.Path, rng: random.Random, digest: str, *options
):
    """Signs a random message, and returns the lines of the test and of its two changed twins."""
    message = rng.randbytes(rng.randrange(1, 300))
    path = folder / "message"
    path.write_bytes(message)
    signature = openssl("dgst", f"-{digest}", "-sign", key, *options, path)
    return [
        f"valid untouched {message.hex()} {signature.hex()}",
        f"invalid signature_changed {message.hex()} {flip_bit(signature, rng).hex()}",
        f"invalid message_changed {flip_bit(message, rng).hex()} {signature.hex()}",
    ]


def rsa_tests(folder: pathlib.Path, rng: random.Random, bits: int, exponent: int) -> list[str]:
    """Returns the lines for a new RSA key, with each hash function and both paddings."""
    key = folder / "key.pem"
    options = [f"rsa_keygen_bits:{bits}", f"rsa_keygen_pubexp:{exponent}"]
    openssl(
        "genpkey", "-algorithm", "RSA", "-out", key, *(x for o in options for x in ("-pkeyopt", o))
    )
    modulus = (
        openssl("rsa", "-in", key, "-modulus", "-noout").decode().strip().split("=")[1].lower()
    )
    modulus = modulus.zfill(len(modulus) + len(modulus) % 2)
    pss = ["-sigopt", "rsa_padding_mode:pss", "-sigopt", "rsa_pss_saltlen:digest"]
    lines = []
    for digest in HASHES:
        for scheme, sigopts in ("rsa_pkcs1", []), ("rsa_pss", pss):
            lines.append(f"key {scheme} {digest} {modulus} {exponent}")
            lines += signed_tests(folder, key, rng, digest, *sigopts)

    return lines


def ecdsa_tests(folder: pathlib.Path, rng: random.Random, curve: str, scheme: str, size: int):
    """Returns the lines for a new ECDSA key with each hash function."""
    key = folder / "key.pem"
    openssl("genpkey", "-algorithm", "EC", "-pkeyopt", f"ec_paramgen_curve:{curve}", "-out", key)
    # The point is the end of the DER encoding
    point = openssl("pkey", "-in", key, "-pubout", "-outform", "DER")[-size:]
    lines = []
    for digest in HASHES:
        lines.append(f"key {scheme} {digest} {point.hex()}")
        for _ in range(SIGNATURES_PER_EC_KEY):
            lines += signed_tests(folder, key, rng, digest)

    return lines


def main() -> int:
    """Makes the signatures and lets the Tulia program judge them."""
    if len(sys.argv) != 3:
        sys.exit(__doc__)

    if shutil.which("openssl") is None:
        print("SKIP: there is no program openssl")
        return 0

    seed = int(os.environ.get("TULIA_TEST_KEY", "0"))
    print(f"TULIA_TEST_KEY={seed}")
    rng = random.Random(seed)
    folder = pathlib.Path(sys.argv[2])
    folder.mkdir(parents=True, exist_ok=True)

    lines = []
    for bits, exponent in RSA_KEYS:
        lines += rsa_tests(folder, rng, bits, exponent)

    for curve in CURVES:
        lines += ecdsa_tests(folder, rng, *curve)

    vectors = folder / "vectors.txt"
    vectors.write_text("\n".join(lines) + "\n")
    return subprocess.run([sys.argv[1], "run", PROGRAM, "--", vectors]).returncode


if __name__ == "__main__":
    sys.exit(main())
