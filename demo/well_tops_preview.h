#pragma once

#include <QByteArray>
#include <QString>

class QDialog;
class QWidget;

// Returns nullptr for JSON that cannot be identified as a well-tops resource.
QDialog* wellTopsPreview(QWidget* parent, const QByteArray& json, const QString& fileName);
QByteArray readWellTopsFile(const QString& path, QString& error);
