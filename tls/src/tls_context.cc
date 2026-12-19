#include "mgkl/tls/tls_context.h"

#include <cstring>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "mgkl/log/logger.h"

namespace mgkl {

namespace {

std::string OpensslError() {
  const unsigned long code = ERR_get_error();

  if (code == 0) {
    return "no OpenSSL error";
  }

  char buf[256];
  ERR_error_string_n(code, buf, sizeof(buf));
  return buf;
}

}  // namespace

TlsContext::TlsContext() : ctx_(SSL_CTX_new(TLS_server_method())) {
  if (!ctx_) {
    error_ = Status::Failure(ErrorCode::kTlsInit, 0);
    LOG_ERROR("TlsContext: SSL_CTX_new failed: %s", OpensslError().c_str());
    return;
  }

  if (SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION) != 1) {
    error_ = Status::Failure(ErrorCode::kTlsInit, 0);
    LOG_ERROR("TlsContext: set min TLS version failed: %s",
              OpensslError().c_str());
    SSL_CTX_free(ctx_);
    ctx_ = nullptr;
    return;
  }

  SSL_CTX_set_options(ctx_,
                      SSL_OP_NO_COMPRESSION | SSL_OP_CIPHER_SERVER_PREFERENCE);
}

TlsContext::~TlsContext() { SSL_CTX_free(ctx_); }

bool TlsContext::LoadCertificate(const std::string& cert_file,
                                 const std::string& key_file) {
  if (!ctx_) {
    return false;
  }

  ERR_clear_error();

  if (SSL_CTX_use_certificate_chain_file(ctx_, cert_file.c_str()) != 1) {
    LOG_ERROR("TlsContext: load certificate %s failed: %s", cert_file.c_str(),
              OpensslError().c_str());
    return false;
  }

  if (SSL_CTX_use_PrivateKey_file(ctx_, key_file.c_str(), SSL_FILETYPE_PEM) !=
      1) {
    LOG_ERROR("TlsContext: load private key %s failed: %s", key_file.c_str(),
              OpensslError().c_str());
    return false;
  }

  if (SSL_CTX_check_private_key(ctx_) != 1) {
    LOG_ERROR("TlsContext: private key mismatch: %s", OpensslError().c_str());
    return false;
  }

  return true;
}

bool TlsContext::GenerateSelfSigned(const std::string& common_name) {
  if (!ctx_) {
    return false;
  }

  ERR_clear_error();
  EVP_PKEY* pkey = EVP_RSA_gen(2048);

  if (!pkey) {
    LOG_ERROR("TlsContext: EVP_RSA_gen failed: %s", OpensslError().c_str());
    return false;
  }

  X509* cert = X509_new();

  if (!cert) {
    EVP_PKEY_free(pkey);
    LOG_ERROR("TlsContext: X509_new failed: %s", OpensslError().c_str());
    return false;
  }

  X509_set_version(cert, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
  X509_gmtime_adj(X509_getm_notBefore(cert), 0);
  X509_gmtime_adj(X509_getm_notAfter(cert), 365L * 24L * 60L * 60L);

  if (X509_set_pubkey(cert, pkey) != 1) {
    X509_free(cert);
    EVP_PKEY_free(pkey);
    LOG_ERROR("TlsContext: X509_set_pubkey failed: %s", OpensslError().c_str());
    return false;
  }

  X509_NAME* name = X509_NAME_new();
  const bool name_ok =
      name &&
      X509_NAME_add_entry_by_txt(
          name, "CN", MBSTRING_ASC,
          reinterpret_cast<const unsigned char*>(common_name.c_str()), -1, -1,
          0) == 1 &&
      X509_set_subject_name(cert, name) == 1 &&
      X509_set_issuer_name(cert, name) == 1;
  X509_NAME_free(name);

  if (!name_ok) {
    X509_free(cert);
    EVP_PKEY_free(pkey);
    LOG_ERROR("TlsContext: set subject failed: %s", OpensslError().c_str());
    return false;
  }

  X509V3_CTX v3ctx;
  X509V3_set_ctx_nodb(&v3ctx);
  X509V3_set_ctx(&v3ctx, cert, cert, nullptr, nullptr, 0);
  const std::string san = "DNS:" + common_name + ",IP:127.0.0.1,IP:::1";
  X509_EXTENSION* ext =
      X509V3_EXT_conf_nid(nullptr, &v3ctx, NID_subject_alt_name, san.c_str());

  if (ext) {
    X509_add_ext(cert, ext, -1);
    X509_EXTENSION_free(ext);
  }

  if (X509_sign(cert, pkey, EVP_sha256()) <= 0) {
    X509_free(cert);
    EVP_PKEY_free(pkey);
    LOG_ERROR("TlsContext: X509_sign failed: %s", OpensslError().c_str());
    return false;
  }

  const bool ok = SSL_CTX_use_certificate(ctx_, cert) == 1 &&
                  SSL_CTX_use_PrivateKey(ctx_, pkey) == 1 &&
                  SSL_CTX_check_private_key(ctx_) == 1;

  if (!ok) {
    LOG_ERROR("TlsContext: install self-signed cert failed: %s",
              OpensslError().c_str());
  }

  X509_free(cert);
  EVP_PKEY_free(pkey);
  return ok;
}

}  // namespace mgkl
