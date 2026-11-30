#pragma once
#include <QString>
#include <string>
class QWidget;
class QDialog;
std::string localHostChannel(const QString& projectPath);
QDialog* showLocalVdbWorkstation(QWidget* parent,const QString& projectPath);
