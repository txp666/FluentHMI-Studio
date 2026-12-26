# Static Mbed TLS v3.6.5 (Apache-2.0) + open62541 v1.4.9 (MPL-2.0) from pinned Git submodules.
# Upstream checkouts remain byte-for-byte untouched; open62541 codegen and patch happen inside build/_deps.
find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
find_package(Git REQUIRED)

set(FHMI_MBEDTLS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mbedtls" CACHE PATH "Official Mbed TLS sources")
set(FHMI_OPEN62541_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/open62541" CACHE PATH "Official open62541 sources")

if(NOT EXISTS "${FHMI_MBEDTLS_ROOT}/include/mbedtls/ssl.h")
    message(FATAL_ERROR "Initialize Mbed TLS submodule: git submodule update --init")
endif()
if(NOT EXISTS "${FHMI_OPEN62541_ROOT}/include/open62541/config.h.in")
    message(FATAL_ERROR "Initialize open62541 submodule: git submodule update --init")
endif()

set(FHMI_MBEDTLS_SOURCES
    # mbedcrypto
    library/aes.c
    library/aesni.c
    library/aesce.c
    library/aria.c
    library/asn1parse.c
    library/asn1write.c
    library/base64.c
    library/bignum.c
    library/bignum_core.c
    library/bignum_mod.c
    library/bignum_mod_raw.c
    library/block_cipher.c
    library/camellia.c
    library/ccm.c
    library/chacha20.c
    library/chachapoly.c
    library/cipher.c
    library/cipher_wrap.c
    library/constant_time.c
    library/cmac.c
    library/ctr_drbg.c
    library/des.c
    library/dhm.c
    library/ecdh.c
    library/ecdsa.c
    library/ecjpake.c
    library/ecp.c
    library/ecp_curves.c
    library/ecp_curves_new.c
    library/entropy.c
    library/entropy_poll.c
    library/error.c
    library/gcm.c
    library/hkdf.c
    library/hmac_drbg.c
    library/lmots.c
    library/lms.c
    library/md.c
    library/md5.c
    library/memory_buffer_alloc.c
    library/nist_kw.c
    library/oid.c
    library/padlock.c
    library/pem.c
    library/pk.c
    library/pk_ecc.c
    library/pk_wrap.c
    library/pkcs12.c
    library/pkcs5.c
    library/pkparse.c
    library/pkwrite.c
    library/platform.c
    library/platform_util.c
    library/poly1305.c
    library/psa_crypto.c
    library/psa_crypto_aead.c
    library/psa_crypto_cipher.c
    library/psa_crypto_client.c
    library/psa_crypto_driver_wrappers_no_static.c
    library/psa_crypto_ecp.c
    library/psa_crypto_ffdh.c
    library/psa_crypto_hash.c
    library/psa_crypto_mac.c
    library/psa_crypto_pake.c
    library/psa_crypto_rsa.c
    library/psa_crypto_se.c
    library/psa_crypto_slot_management.c
    library/psa_crypto_storage.c
    library/psa_its_file.c
    library/psa_util.c
    library/ripemd160.c
    library/rsa.c
    library/rsa_alt_helpers.c
    library/sha1.c
    library/sha256.c
    library/sha512.c
    library/sha3.c
    library/threading.c
    library/timing.c
    library/version.c
    library/version_features.c
    # mbedx509
    library/pkcs7.c
    library/x509.c
    library/x509_create.c
    library/x509_crl.c
    library/x509_crt.c
    library/x509_csr.c
    library/x509write.c
    library/x509write_crt.c
    library/x509write_csr.c
    # mbedtls
    library/debug.c
    library/mps_reader.c
    library/mps_trace.c
    library/net_sockets.c
    library/ssl_cache.c
    library/ssl_ciphersuites.c
    library/ssl_client.c
    library/ssl_cookie.c
    library/ssl_debug_helpers_generated.c
    library/ssl_msg.c
    library/ssl_ticket.c
    library/ssl_tls.c
    library/ssl_tls12_client.c
    library/ssl_tls12_server.c
    library/ssl_tls13_keys.c
    library/ssl_tls13_server.c
    library/ssl_tls13_client.c
    library/ssl_tls13_generic.c
    # 3rdparty built-ins required by Mbed TLS 3.6
    3rdparty/everest/library/everest.c
    3rdparty/everest/library/x25519.c
    3rdparty/everest/library/Hacl_Curve25519_joined.c
    3rdparty/p256-m/p256-m_driver_entrypoints.c
    3rdparty/p256-m/p256-m/p256-m.c
)
list(TRANSFORM FHMI_MBEDTLS_SOURCES PREPEND "${FHMI_MBEDTLS_ROOT}/")

add_library(fhmi_mbedtls STATIC ${FHMI_MBEDTLS_SOURCES})
set_target_properties(fhmi_mbedtls PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    AUTOMOC OFF
    AUTORCC OFF
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(fhmi_mbedtls
    SYSTEM PUBLIC "${FHMI_MBEDTLS_ROOT}/include"
    SYSTEM PRIVATE
        "${FHMI_MBEDTLS_ROOT}/library"
        "${FHMI_MBEDTLS_ROOT}/3rdparty/everest/include"
        "${FHMI_MBEDTLS_ROOT}/3rdparty/everest/include/everest"
        "${FHMI_MBEDTLS_ROOT}/3rdparty/everest/include/everest/kremlib"
        "${FHMI_MBEDTLS_ROOT}/3rdparty/p256-m"
        "${FHMI_MBEDTLS_ROOT}/3rdparty/p256-m/p256-m"
)
if(MSVC)
    target_compile_options(fhmi_mbedtls PRIVATE /W0)
    target_compile_definitions(fhmi_mbedtls PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)
    target_link_libraries(fhmi_mbedtls PUBLIC bcrypt ws2_32)
else()
    target_compile_options(fhmi_mbedtls PRIVATE -w)
endif()

# Configure open62541 config.h and generate the minimal multi-arch amalgamation into build/_deps.
set(FHMI_OPEN62541_GEN "${CMAKE_BINARY_DIR}/_deps/open62541-gen")
file(MAKE_DIRECTORY "${FHMI_OPEN62541_GEN}/src_generated/open62541")

function(fhmi_configure_open62541_config template_in config_out)
    set(OPEN62541_VER_MAJOR 1)
    set(OPEN62541_VER_MINOR 4)
    set(OPEN62541_VER_PATCH 9)
    set(OPEN62541_VER_LABEL "")
    set(OPEN62541_VER_COMMIT "v1.4.9")
    set(OPEN62541_VERSION "v1.4.9")
    set(UA_LOGLEVEL 100)
    set(UA_MULTITHREADING 0)
    set(UA_ENABLE_AMALGAMATION ON)
    set(UA_ENABLE_METHODCALLS ON)
    set(UA_ENABLE_NODEMANAGEMENT ON)
    set(UA_ENABLE_SUBSCRIPTIONS ON)
    set(UA_ENABLE_DIAGNOSTICS ON)
    set(UA_ENABLE_PARSING ON)
    set(UA_ENABLE_JSON_ENCODING ON)
    set(UA_ENABLE_ENCRYPTION_MBEDTLS ON)
    set(UA_ENABLE_STATUSCODE_DESCRIPTIONS ON)
    set(UA_ENABLE_TYPEDESCRIPTION ON)
    set(UA_ENABLE_NODESET_COMPILER_DESCRIPTIONS ON)
    set(UA_ENABLE_DISCOVERY ON)
    set(UA_ENABLE_DISCOVERY_SEMAPHORE ON)
    configure_file("${template_in}" "${config_out}")
endfunction()

fhmi_configure_open62541_config(
    "${FHMI_OPEN62541_ROOT}/include/open62541/config.h.in"
    "${FHMI_OPEN62541_GEN}/src_generated/open62541/config.h"
)

set(FHMI_OPEN62541_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/open62541-threadlocal-rng.patch")
set(FHMI_OPEN62541_GEN_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_open62541.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${FHMI_OPEN62541_GEN_SCRIPT}"
    "${FHMI_OPEN62541_PATCH}"
    "${FHMI_OPEN62541_ROOT}/include/open62541/config.h.in"
)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${FHMI_OPEN62541_GEN_SCRIPT}"
            "${FHMI_OPEN62541_ROOT}" "${FHMI_OPEN62541_GEN}" "${GIT_EXECUTABLE}" "${FHMI_OPEN62541_PATCH}"
    RESULT_VARIABLE fhmi_ua_gen_rc
    ERROR_VARIABLE fhmi_ua_gen_err
)
if(NOT fhmi_ua_gen_rc EQUAL 0)
    message(FATAL_ERROR "Failed to generate open62541 amalgamation (${fhmi_ua_gen_rc}): ${fhmi_ua_gen_err}")
endif()

add_library(fhmi_open62541 STATIC "${FHMI_OPEN62541_GEN}/open62541.c")
set_target_properties(fhmi_open62541 PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    AUTOMOC OFF
    AUTORCC OFF
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(fhmi_open62541 SYSTEM PUBLIC "${FHMI_OPEN62541_GEN}")
target_link_libraries(fhmi_open62541 PUBLIC fhmi_mbedtls Threads::Threads)
target_compile_definitions(fhmi_open62541 PUBLIC UA_FLOAT_IEEE754=1)
if(WIN32)
    target_compile_definitions(fhmi_open62541
        PUBLIC UA_ARCHITECTURE_WIN32
        PRIVATE _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX
    )
    if(MSVC)
        target_compile_options(fhmi_open62541 PRIVATE /W0)
    else()
        target_compile_options(fhmi_open62541 PRIVATE -w)
    endif()
    target_link_libraries(fhmi_open62541 PUBLIC ws2_32 iphlpapi bcrypt crypt32)
else()
    target_compile_definitions(fhmi_open62541
        PUBLIC UA_ARCHITECTURE_POSIX
        PRIVATE $<$<BOOL:${APPLE}>:_DARWIN_C_SOURCE=1>
    )
    target_compile_options(fhmi_open62541 PRIVATE -w)
    target_link_libraries(fhmi_open62541 PUBLIC m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(fhmi_open62541 PUBLIC rt)
    endif()
endif()
