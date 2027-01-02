# RSA and ECDSA verification of std/crypto against signatures that others made

file(GLOB wycheproof CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tests/data/wycheproof/*.txt)
add_test(
    NAME crypto.wycheproof
    COMMAND
        $<TARGET_FILE:tulia> run --deny-warnings ${CMAKE_CURRENT_SOURCE_DIR}/verify_vectors.tul --
        ${wycheproof}
)

add_test(
    NAME crypto.openssl
    COMMAND
        python3 ${CMAKE_CURRENT_SOURCE_DIR}/check_openssl.py $<TARGET_FILE:tulia>
        ${CMAKE_CURRENT_BINARY_DIR}/openssl
)
set_tests_properties(crypto.openssl PROPERTIES LABELS random SKIP_REGULAR_EXPRESSION "^SKIP:")
