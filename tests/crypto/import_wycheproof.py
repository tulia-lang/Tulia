#!/usr/bin/env python3
"""Writes tests/data/wycheproof from a checkout of https://github.com/C2SP/wycheproof.

Usage: tests/crypto/import_wycheproof.py <testvectors_v1 of the checkout>

Keeps the key, the message, the signature and the verdict of each test, in the format that
tests/crypto/verify_vectors.tul describes. Afterwards, note the commit in the README there.
"""

import json
import pathlib
import sys

OUT = pathlib.Path(__file__).resolve().parent.parent / "data" / "wycheproof"
HASHES = {"SHA-256": ("sha256", 32), "SHA-384": ("sha384", 48), "SHA-512": ("sha512", 64)}
FILES = [
    "ecdsa_secp256r1_sha256",
    "ecdsa_secp256r1_sha512",
    "ecdsa_secp384r1_sha256",
    "ecdsa_secp384r1_sha384",
    "ecdsa_secp384r1_sha512",
    "rsa_signature_2048_sha256",
    "rsa_signature_2048_sha384",
    "rsa_signature_2048_sha512",
    "rsa_signature_3072_sha256",
    "rsa_signature_4096_sha384",
    "rsa_signature_8192_sha512",
    "rsa_pss_2048_sha256_mgf1_32",
    "rsa_pss_2048_sha384_mgf1_48",
    "rsa_pss_3072_sha256_mgf1_32",
    "rsa_pss_4096_sha512_mgf1_64",
    # Signed with settings that std/crypto refuses: no salt, another hash for the mask, short salt
    "rsa_pss_2048_sha256_mgf1_0",
    "rsa_pss_2048_sha256_mgf1sha1_20",
    "rsa_pss_4096_sha512_mgf1_32",
]
# Files of which only the first tests are kept, to save space: the rest says little that is new
FIRST_TESTS = {
    "rsa_signature_8192_sha512": 60,
    "rsa_pss_2048_sha256_mgf1_0": 10,
    "rsa_pss_2048_sha256_mgf1sha1_20": 10,
    "rsa_pss_4096_sha512_mgf1_32": 10,
}


def key_line(group: dict) -> str:
    """Returns the line that describes the key of a group of tests."""
    key, (name, _) = group["publicKey"], HASHES[group["sha"]]
    if group["type"] == "EcdsaVerify":
        curve = {"secp256r1": "ecdsa_p256", "secp384r1": "ecdsa_p384"}[key["curve"]]
        return f"key {curve} {name} {key['uncompressed']}"

    scheme = {"RsassaPkcs1Verify": "rsa_pkcs1", "RsassaPssVerify": "rsa_pss"}[group["type"]]
    # The zero byte of the sign in DER does not belong to the number
    modulus = key["modulus"].removeprefix("00")
    return f"key {scheme} {name} {modulus} {int(key['publicExponent'], 16)}"


def supported(group: dict) -> bool:
    """Tells whether std/crypto accepts the settings of a group at all."""
    if group["type"] != "RsassaPssVerify":
        return True

    return group["mgfSha"] == group["sha"] and group["sLen"] == HASHES[group["sha"]][1]


def convert(source: pathlib.Path, first_tests: int | None) -> str:
    """Returns the tests of one file of Wycheproof as text, or the first ones of each key."""
    lines = [f"# From testvectors_v1/{source.name} of Wycheproof (Apache License 2.0)"]
    for group in json.loads(source.read_text())["testGroups"]:
        lines += ["", key_line(group)]
        for test in group["tests"][:first_tests]:
            # "acceptable" are PKCS#1 blocks without NULL, which RFC 8017 does not allow to sign
            valid = test["result"] == "valid" and supported(group)
            verdict = "valid" if valid else "invalid"
            lines.append(f"{verdict} {test['tcId']} {test['msg'] or '-'} {test['sig'] or '-'}")

    return "\n".join(lines) + "\n"


def main() -> None:
    """Writes every file."""
    if len(sys.argv) != 2:
        sys.exit(__doc__)

    folder = pathlib.Path(sys.argv[1])
    OUT.mkdir(parents=True, exist_ok=True)
    for name in FILES:
        text = convert(folder / f"{name}_test.json", FIRST_TESTS.get(name))
        (OUT / f"{name}.txt").write_text(text)


if __name__ == "__main__":
    main()
