#include "transport_p.h"
#include <QHostAddress>
#include <QNetworkReply>
#include <QSslError>
#include <QSslSocket>
#include <algorithm>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#endif

namespace paleo::data::vdb {
namespace {
#ifdef Q_OS_WIN
// The intermediate is input to path building. Only the configured root is a trust anchor.
struct WindowsTrust {
    HCERTSTORE roots = CertOpenStore(CERT_STORE_PROV_MEMORY,0,0,CERT_STORE_CREATE_NEW_FLAG,nullptr);
    HCERTSTORE other = CertOpenStore(CERT_STORE_PROV_MEMORY,0,0,CERT_STORE_CREATE_NEW_FLAG,nullptr);
    HCERTCHAINENGINE engine = nullptr;
    PCCERT_CONTEXT leaf = nullptr;
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    ~WindowsTrust() {
        if (chain) CertFreeCertificateChain(chain);
        if (leaf) CertFreeCertificateContext(leaf);
        if (engine) CertFreeCertificateChainEngine(engine);
        if (other) CertCloseStore(other,0);
        if (roots) CertCloseStore(roots,0);
    }
};
bool addCert(HCERTSTORE store,const QSslCertificate& cert,PCCERT_CONTEXT* context = nullptr) {
    const auto bytes=cert.toDer();
    return !bytes.isEmpty() && CertAddEncodedCertificateToStore(store,X509_ASN_ENCODING,
        reinterpret_cast<const BYTE*>(bytes.constData()),DWORD(bytes.size()),CERT_STORE_ADD_ALWAYS,context);
}
bool siteChain(const QList<QSslCertificate>& peer,const QSslCertificate& root,
               const QSslCertificate& intermediate,const QString& host) {
    WindowsTrust trust;
    if (!trust.roots || !trust.other || peer.isEmpty() || !addCert(trust.roots,root) ||
        !addCert(trust.other,intermediate) || !addCert(trust.other,peer.first(),&trust.leaf)) return false;
    for (qsizetype j=1;j<peer.size();++j) if (!addCert(trust.other,peer[j])) return false;
    CERT_CHAIN_ENGINE_CONFIG config{};
    config.cbSize=sizeof(config);
    config.hExclusiveRoot=trust.roots;
    config.dwFlags=CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
    if (!CertCreateCertificateChainEngine(&config,&trust.engine)) return false;
    CERT_CHAIN_PARA para{};
    para.cbSize=sizeof(para);
    char oid[]=szOID_PKIX_KP_SERVER_AUTH;
    char* usage=oid;
    para.RequestedUsage.dwType=USAGE_MATCH_TYPE_AND;
    para.RequestedUsage.Usage={1,&usage};
    if (!CertGetCertificateChain(trust.engine,trust.leaf,nullptr,trust.other,&para,
            CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL,nullptr,&trust.chain) || trust.chain->TrustStatus.dwErrorStatus)
        return false;
    auto server=host.toStdWString();
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl{};
    ssl.cbSize=sizeof(ssl);
    ssl.dwAuthType=AUTHTYPE_SERVER;
    ssl.pwszServerName=server.data();
    CERT_CHAIN_POLICY_PARA policy{};
    policy.cbSize=sizeof(policy);
    policy.pvExtraPolicyPara=&ssl;
    CERT_CHAIN_POLICY_STATUS status{};
    status.cbSize=sizeof(status);
    return CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL,trust.chain,&policy,&status) && status.dwError==0;
}
#endif
bool peerMatches(QNetworkReply& reply,const QSslCertificate& root,
                 const QSslCertificate& issuer,TrustMode mode) {
    const auto chain=reply.sslConfiguration().peerCertificateChain();
    if (chain.isEmpty()) return false;
    QHostAddress address;
    if (address.setAddress(reply.url().host())) {
        const auto sans=chain.front().subjectAlternativeNames().values(QSsl::IpAddressEntry);
        if (std::none_of(sans.cbegin(),sans.cend(),[&](const QString& san){return QHostAddress(san)==address;}))
            return false;
    }
    if (mode==TrustMode::DevelopmentHttps) return chain.front()==root;
#ifdef Q_OS_WIN
    return siteChain(chain,root,issuer,reply.url().host());
#else
    // Qt's VerifyPeer checks the hostname and validates the chain against the configured root.
    // On non-Windows platforms the server must supply intermediate certificates in the handshake.
    Q_UNUSED(issuer);
    return true;
#endif
}
}
void installPeerValidation(QNetworkReply& reply,const QSslCertificate& root,
                           const QSslCertificate& issuer,TrustMode mode) {
    QObject::connect(&reply,&QNetworkReply::encrypted,&reply,[&reply,root,issuer,mode] {
        if (!peerMatches(reply,root,issuer,mode)) {
            reply.setProperty("vdbTrustFailed",true);
            reply.abort();
        }
    });
#ifdef Q_OS_WIN
    QObject::connect(&reply,&QNetworkReply::sslErrors,&reply,[&reply,root,issuer,mode](const QList<QSslError>& errors) {
        if (mode!=TrustMode::SiteHttps || errors.isEmpty()) return;
        for (const auto& error:errors) {
            switch (error.error()) {
            case QSslError::UnableToGetIssuerCertificate:
            case QSslError::UnableToGetLocalIssuerCertificate:
            case QSslError::UnableToVerifyFirstCertificate:
            case QSslError::CertificateUntrusted:
            case QSslError::SelfSignedCertificateInChain: break;
            default: return;
            }
        }
        // A03/A04 supply this issuer locally. Accept only the independently validated path,
        // on this connection, with the same hostname, EKU and exclusive trust root.
        if (peerMatches(reply,root,issuer,mode)) reply.ignoreSslErrors(errors);
    });
#endif
}
} // namespace paleo::data::vdb
