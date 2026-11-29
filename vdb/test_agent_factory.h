#pragma once
#include "paleo_data/vdb_transport.h"

namespace paleo::data::vdb {
class TransportFixture {
public:
    static std::unique_ptr<Transport> create(TransportSettings s,unsigned short port,std::optional<MultipartProfile> p={}) {
        return std::unique_ptr<Transport>(new Transport(std::move(s),std::move(p),port));
    }
};
}