/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_TLS_FIXTURE_H
#define DENEB_TEST_TLS_FIXTURE_H

/* A synthetic certificate made like deneb-web-certificate makes one:
 * P-256, CN and SAN deneb.local, extendedKeyUsage serverAuth. Its key was
 * discarded. */
static const char tls_fixture[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIBrjCCAVWgAwIBAgIUYwqda4ldIm78a51YXZzGlO2Gi8gwCgYIKoZIzj0EAwIw\n"
    "FjEUMBIGA1UEAwwLZGVuZWIubG9jYWwwHhcNMjYxMjE1MTYwNDE1WhcNMzYxMjEy\n"
    "MTYwNDE1WjAWMRQwEgYDVQQDDAtkZW5lYi5sb2NhbDBZMBMGByqGSM49AgEGCCqG\n"
    "SM49AwEHA0IABECx0e5OtcVlv2kbgmJ02K1XNa9V9MVvOmuDjP5JSyxJMFJO8m+m\n"
    "Nqi3vPSmO2/rUWX4rYTE7EKTXRFv+95NnhGjgYAwfjAdBgNVHQ4EFgQUooaE/Mak\n"
    "2QNJUN4K1wbkNxr4B9wwHwYDVR0jBBgwFoAUooaE/Mak2QNJUN4K1wbkNxr4B9ww\n"
    "DwYDVR0TAQH/BAUwAwEB/zATBgNVHSUEDDAKBggrBgEFBQcDATAWBgNVHREEDzAN\n"
    "ggtkZW5lYi5sb2NhbDAKBggqhkjOPQQDAgNHADBEAiAUE9KRVl5xM5eMzsAHFnSn\n"
    "t6djvqlJlF08q/wgE/PIJQIgUscB/akocIu/mo2B6cPuOdFaIPUlQgQDiTRvEq9q\n"
    "XU8=\n"
    "-----END CERTIFICATE-----\n";

/* Stands in for the key that follows the certificate in server.pem. The
 * label is split so no scanner mistakes this file for a key. */
#define TLS_FIXTURE_TRAILER "-----BEGIN EC PRIVATE" " KEY-----\nnot parsed\n"

/* `openssl x509 -noout -fingerprint -sha256` (OpenSSL 3.5.7) of tls_fixture. */
static const char tls_fixture_openssl[] =
    "FA:58:95:62:6C:1E:57:62:A8:72:0D:0E:B7:9D:EB:E7:"
    "07:E7:7C:56:06:F1:74:48:8C:73:32:F5:8B:69:A8:46";

/* The same value as the touchscreen shows it. */
static const char tls_fixture_display[] =
    "FA:58:95:62:6C:1E:57:62\n"
    "A8:72:0D:0E:B7:9D:EB:E7\n"
    "07:E7:7C:56:06:F1:74:48\n"
    "8C:73:32:F5:8B:69:A8:46";

/* The certificate half of a server.pem made by deneb-web-certificate with
 * OpenWrt v25.12.6's px5g-mbedtls (release 11), built on the host against
 * the Mbed TLS 3.6.7 that OpenWrt pins. Its key was discarded. */
static const char tls_fixture_px5g[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIBoDCCAUWgAwIBAgIIfqXD9XhktVEwCgYIKoZIzj0EAwIwFjEUMBIGA1UEAwwL\n"
    "ZGVuZWIubG9jYWwwHhcNMjYxMjE1MTcwNDI1WhcNMzYxMjEyMTcwNDI1WjAWMRQw\n"
    "EgYDVQQDDAtkZW5lYi5sb2NhbDBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABCxV\n"
    "oqW+DXwHpE6H14PyIv+3DzIHQ8GjIRvXVNAnzLL2M4hn5nqupyumMrWqFhHWGRl0\n"
    "ewxwd5flU+ROhvGLeZGjfTB7MAkGA1UdEwQCMAAwHQYDVR0OBBYEFBWt1masNg7H\n"
    "F3+1sGUq7OKQSfteMB8GA1UdIwQYMBaAFBWt1masNg7HF3+1sGUq7OKQSfteMBYG\n"
    "A1UdEQQPMA2CC2RlbmViLmxvY2FsMBYGA1UdJQEB/wQMMAoGCCsGAQUFBwMBMAoG\n"
    "CCqGSM49BAMCA0kAMEYCIQC7a/uJd1+YfGfAI+N8eGe6GgctYddvdr/vNhXTtuy/\n"
    "CQIhAPydLRAz/RMb26DaB4S/bgXDcvwiQEpJWkoPZvqoukla\n"
    "-----END CERTIFICATE-----\n";

/* `openssl x509 -noout -fingerprint -sha256` (OpenSSL 3.5.7) of tls_fixture_px5g. */
static const char tls_fixture_px5g_openssl[] =
    "9F:71:AC:EA:B2:FB:00:63:97:57:D0:47:06:4D:38:D5:"
    "EE:4F:69:73:D8:51:44:12:84:C7:CF:F8:2E:A3:51:72";

#endif
