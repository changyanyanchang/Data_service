#pragma once
#include "window.h"
#include "paleo_data/vdb_workstation.h"
#include <functional>
class QString;
class QWidget;
QWidget* createVdbProjectPanel(const QString& directory,
    std::function<paleo::data::vdb::AgentConnection()> connection,
    const VdbWindowOptions& options,QWidget* parent);
