# Mbed TLS cryptographic runtime

FluentHMI Studio and exported runtimes statically link **Mbed TLS v3.6.5 LTS**, licensed under the **Apache License 2.0** (see `LICENSE` in this directory).

The unmodified official source is pinned by the Git submodule at:

https://github.com/Mbed-TLS/mbedtls/tree/e185d7fd85499c8ce5ca2a54f5cf8fe7dbe3f8df

Mbed TLS provides the cryptographic and X.509 certificate backend (`Basic256Sha256` `Sign` / `SignAndEncrypt`, RSA-2048 client certificate generation, and server certificate verification) for the native OPC UA client (`open62541`). The upstream submodule is built unmodified via `cmake/OpcUa.cmake`.
