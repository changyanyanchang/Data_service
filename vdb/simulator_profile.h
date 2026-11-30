#pragma once
#include "paleo_data/vdb_transport.h"
#include <QByteArray>
#include <QFileInfo>
#include <QString>

namespace paleo::data::vdb::simulator {
inline unsigned short localPort(const char* variable,unsigned short fallback){
    const auto raw=qgetenv(variable);
    if(raw.isEmpty())return fallback;
    bool ok=false;
    const auto port=raw.toUInt(&ok);
    if(!ok || port<1024 || port>65535 || port==9876 || QByteArray::number(port)!=raw)
        throw TransportError(TransportFailure::Configuration,"Invalid local simulator port");
    return static_cast<unsigned short>(port);
}
inline unsigned short helperPort(){return localPort("PALEO_VDB_SIM_HELPER_PORT",19876);}
inline unsigned short apiPort(){return localPort("PALEO_VDB_SIM_API_PORT",19877);}
inline TransportSettings settings(){
    if(apiPort()==helperPort())throw TransportError(TransportFailure::Configuration,"The simulator requires two different ports");
    TransportSettings s;
    s.software="paleo-vdb-fixture";
    s.softwareVersion="1.0.0";
    const auto anchor=qEnvironmentVariable("PALEO_VDB_SIM_CA");
    const auto issuer=qEnvironmentVariable("PALEO_VDB_SIM_ISSUER");
    if((!issuer.isEmpty() && anchor.isEmpty()) ||
       (!anchor.isEmpty() && !QFileInfo(anchor).isAbsolute()) ||
       (!issuer.isEmpty() && !QFileInfo(issuer).isAbsolute()))
        throw TransportError(TransportFailure::Configuration,"Expected absolute local simulator certificate paths");
    s.trustAnchorFile=anchor.toStdString();s.intermediateCaFile=issuer.toStdString();
    s.trust=anchor.isEmpty()?TrustMode::DevelopmentHttp:(issuer.isEmpty()?TrustMode::DevelopmentHttps:TrustMode::SiteHttps);
    s.expectedBaseUrl=(anchor.isEmpty()?"http://127.0.0.1:":"https://127.0.0.1:")+std::to_string(apiPort())+"/vdb/sim";
    return s;
}
}
