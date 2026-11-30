#pragma once
#include <QString>

class QWidget;
class QDialog;

QDialog* openInstalledLocalVdb(QWidget* parent,const QString& project,const QString& stateDirectory={});
