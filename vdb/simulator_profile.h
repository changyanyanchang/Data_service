#pragma once
#include "paleo_data/vdb_transport.h"
#include <QByteArray>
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
    s.expectedBaseUrl="http://127.0.0.1:"+std::to_string(apiPort())+"/vdb/sim";
    s.trust=TrustMode::DevelopmentHttp;
    return s;
}
}
