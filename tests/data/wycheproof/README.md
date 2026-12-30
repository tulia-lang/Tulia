# Test vectors of Project Wycheproof

Signatures from [Wycheproof](https://github.com/C2SP/wycheproof), folder `testvectors_v1`, commit `cb2308fa39a7451e03405ef4796d62dc9924d82d`. They are under the Apache License 2.0, see [LICENSE](LICENSE).

The files are changed: only keys, messages, signatures and verdicts are kept, in the format that [verify_vectors.tul](../../crypto/verify_vectors.tul) describes, and only the first tests of some files. `tests/crypto/import_wycheproof.py` writes them from a checkout of Wycheproof.

Two kinds of tests count as `invalid` here although Wycheproof says otherwise:

- `acceptable` ones: PKCS#1 blocks without the NULL parameter that RFC 8017 asks for.
- RSA-PSS signatures whose salt is not as long as the hash, or that use another hash function for the mask. `std.crypto` refuses these settings.
