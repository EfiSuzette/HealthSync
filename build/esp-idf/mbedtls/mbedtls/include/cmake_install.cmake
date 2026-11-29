# Install script for directory: /home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include

# Set the install prefix
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "/usr/local")
endif()
string(REGEX REPLACE "/$" "" CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

# Set the install configuration name.
if(NOT DEFINED CMAKE_INSTALL_CONFIG_NAME)
  if(BUILD_TYPE)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" ""
           CMAKE_INSTALL_CONFIG_NAME "${BUILD_TYPE}")
  else()
    set(CMAKE_INSTALL_CONFIG_NAME "")
  endif()
  message(STATUS "Install configuration: \"${CMAKE_INSTALL_CONFIG_NAME}\"")
endif()

# Set the component getting installed.
if(NOT CMAKE_INSTALL_COMPONENT)
  if(COMPONENT)
    message(STATUS "Install component: \"${COMPONENT}\"")
    set(CMAKE_INSTALL_COMPONENT "${COMPONENT}")
  else()
    set(CMAKE_INSTALL_COMPONENT)
  endif()
endif()

# Is this installation the result of a crosscompile?
if(NOT DEFINED CMAKE_CROSSCOMPILING)
  set(CMAKE_CROSSCOMPILING "TRUE")
endif()

# Set path to fallback-tool for dependency-resolution.
if(NOT DEFINED CMAKE_OBJDUMP)
  set(CMAKE_OBJDUMP "/home/fsztt/.espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin/xtensa-esp32s3-elf-objdump")
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/mbedtls" TYPE FILE PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ FILES
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/aes.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/aria.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/asn1.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/asn1write.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/base64.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/bignum.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/block_cipher.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/build_info.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/camellia.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ccm.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/chacha20.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/chachapoly.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/check_config.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/cipher.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/cmac.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/compat-2.x.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_adjust_legacy_crypto.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_adjust_legacy_from_psa.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_adjust_psa_from_legacy.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_adjust_psa_superset_legacy.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_adjust_ssl.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_adjust_x509.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/config_psa.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/constant_time.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ctr_drbg.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/debug.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/des.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/dhm.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ecdh.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ecdsa.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ecjpake.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ecp.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/entropy.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/error.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/gcm.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/hkdf.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/hmac_drbg.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/lms.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/mbedtls_config.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/md.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/md5.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/memory_buffer_alloc.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/net_sockets.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/nist_kw.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/oid.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/pem.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/pk.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/pkcs12.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/pkcs5.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/pkcs7.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/platform.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/platform_time.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/platform_util.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/poly1305.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/private_access.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/psa_util.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ripemd160.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/rsa.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/sha1.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/sha256.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/sha3.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/sha512.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ssl.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ssl_cache.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ssl_ciphersuites.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ssl_cookie.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/ssl_ticket.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/threading.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/timing.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/version.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/x509.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/x509_crl.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/x509_crt.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/mbedtls/x509_csr.h"
    )
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/psa" TYPE FILE PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ FILES
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/build_info.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_adjust_auto_enabled.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_adjust_config_dependencies.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_adjust_config_key_pair_types.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_adjust_config_synonyms.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_builtin_composites.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_builtin_key_derivation.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_builtin_primitives.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_compat.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_config.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_driver_common.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_driver_contexts_composites.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_driver_contexts_key_derivation.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_driver_contexts_primitives.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_extra.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_legacy.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_platform.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_se_driver.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_sizes.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_struct.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_types.h"
    "/home/fsztt/esp-idf-v5.5.5/components/mbedtls/mbedtls/include/psa/crypto_values.h"
    )
endif()

string(REPLACE ";" "\n" CMAKE_INSTALL_MANIFEST_CONTENT
       "${CMAKE_INSTALL_MANIFEST_FILES}")
if(CMAKE_INSTALL_LOCAL_ONLY)
  file(WRITE "/home/fsztt/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/esp-idf/mbedtls/mbedtls/include/install_local_manifest.txt"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
endif()
