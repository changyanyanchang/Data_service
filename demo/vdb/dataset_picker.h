#pragma once
#include "paleo_data/vdb_workstation.h"
#include <QComboBox>

// Keep the full platform grant visible, but select only directions implemented
// by this host. The platform typeId is scoped to the selected connection.
class VdbDatasetPicker final : public QComboBox {
public:
    explicit VdbDatasetPicker(paleo::data::VdbDirection direction);
    QString replaceCatalog(const std::vector<paleo::data::vdb::DatasetChoice>& choices);
    QStringList selectedIdentity() const;
    QString selectedDetails() const;
private:
    const paleo::data::VdbDirection direction_;
};
