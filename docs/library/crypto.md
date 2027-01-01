# Public signatures (`std/crypto`)

Certificates of public websites are signed with RSA or ECDSA. `std/crypto` can check such signatures. It cannot make them: to sign something yourself, use `ed25519_sign`.

> **Not audited.** The cryptography of `std` is written in Tulia and no independent expert has reviewed it yet.

## At a glance

| Function | Public key | Signature |
| --- | --- | --- |
| `rsa_pkcs1_verify(modulus, exponent, hash, msg, signature)` | RSA, 2048 to 8192 bits | PKCS#1 v1.5 ([RFC 8017](https://www.rfc-editor.org/rfc/rfc8017), 8.2) |
| `rsa_pss_verify(modulus, exponent, hash, msg, signature)` | RSA, 2048 to 8192 bits | PSS (RFC 8017, 8.1) |
| `ecdsa_p256_verify(public_key, hash, msg, signature)` | a point of P-256, 65 bytes | ECDSA ([FIPS 186-5](https://csrc.nist.gov/pubs/fips/186-5/final)) |
| `ecdsa_p384_verify(public_key, hash, msg, signature)` | a point of P-384, 97 bytes | ECDSA |

`hash` is `SignatureHash.Sha256`, `SignatureHash.Sha384` or `SignatureHash.Sha512`, and each function takes all three. SHA-1 is not supported, since signatures made with it can be forged.

`msg` is the message itself, not its hash. The function hashes it, so a hash of the wrong kind or length cannot be passed by mistake. There is no function that takes a finished hash.

## Verifying a signature

Every function returns `Result![(), CryptoError]`. Only `Ok` means that the owner of the key signed exactly this message:

```tulia run
import "std/crypto";

// The public key and the signature of "sample" from RFC 6979, A.2.5
const PUBLIC_KEY: [65]u8 = [
    0x04, 0x60, 0xfe, 0xd4, 0xba, 0x25, 0x5a, 0x9d, 0x31, 0xc9, 0x61, 0xeb,
    0x74, 0xc6, 0x35, 0x6d, 0x68, 0xc0, 0x49, 0xb8, 0x92, 0x3b, 0x61, 0xfa,
    0x6c, 0xe6, 0x69, 0x62, 0x2e, 0x60, 0xf2, 0x9f, 0xb6, 0x79, 0x03, 0xfe,
    0x10, 0x08, 0xb8, 0xbc, 0x99, 0xa4, 0x1a, 0xe9, 0xe9, 0x56, 0x28, 0xbc,
    0x64, 0xf2, 0xf1, 0xb2, 0x0c, 0x2d, 0x7e, 0x9f, 0x51, 0x77, 0xa3, 0xc2,
    0x94, 0xd4, 0x46, 0x22, 0x99,
];
const SIGNATURE: [72]u8 = [
    0x30, 0x46, 0x02, 0x21, 0x00, 0xef, 0xd4, 0x8b, 0x2a, 0xac, 0xb6, 0xa8,
    0xfd, 0x11, 0x40, 0xdd, 0x9c, 0xd4, 0x5e, 0x81, 0xd6, 0x9d, 0x2c, 0x87,
    0x7b, 0x56, 0xaa, 0xf9, 0x91, 0xc3, 0x4d, 0x0e, 0xa8, 0x4e, 0xaf, 0x37,
    0x16, 0x02, 0x21, 0x00, 0xf7, 0xcb, 0x1c, 0x94, 0x2d, 0x65, 0x7c, 0x41,
    0xd4, 0x36, 0xc7, 0xa1, 0xb6, 0xe2, 0x9f, 0x65, 0xf3, 0xe9, 0x00, 0xdb,
    0xb9, 0xaf, 0xf4, 0x06, 0x4d, 0xc4, 0xab, 0x2f, 0x84, 0x3a, 0xcd, 0xa8,
];

fun main() {
    const hash = crypto.SignatureHash.Sha256;
    const good = crypto.ecdsa_p256_verify(PUBLIC_KEY[..], hash, "sample" as []u8, SIGNATURE[..]);
    println(f"sample: {good.is_ok()}");
    const bad = crypto.ecdsa_p256_verify(PUBLIC_KEY[..], hash, "simple" as []u8, SIGNATURE[..]);
    println(f"simple: {bad.is_ok()}"); // one changed letter is enough
}
```

```text output
sample: true
simple: false
```

## What is accepted

Anything outside of these rules is an error, never a guess:

- **RSA keys**: `modulus` is big-endian without leading zero bytes, and odd. The `INTEGER` of a certificate often starts with a zero byte, which has to be left out. `exponent` is odd, at least 3, and below 2^31.
- **RSA signatures** are exactly as long as the modulus and stand for a smaller number.
- **PKCS#1 v1.5**: the whole padded block has to be the expected one, byte for byte.
- **PSS**: the mask uses the same hash function as the message, and the salt is as long as the hash. TLS 1.3 requires both.
- **ECDSA keys** are uncompressed points (`04`, x, y) that lie on the curve.
- **ECDSA signatures** are the strict DER encoding of `SEQUENCE { INTEGER r, INTEGER s }`, as in certificates and in TLS, with both numbers from 1 to the order of the curve less 1.

The error tells the cases apart: `InvalidLength` and `InvalidEncoding` for a key or a signature that breaks a rule above, `AuthenticationFailed` for a signature that does not belong to the message. A program that only wants to know whether to trust the message treats them all the same.

## Why there is no signing

The time that these functions take depends on the numbers they work with. That is harmless here, since a public key, a message and its signature are no secrets. A signing function with the same arithmetic would reveal the private key to whoever measures it.
