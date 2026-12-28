#pragma once
class QQmlEngine;
class QDir;
namespace ws::preview {
bool checkContentPane(QQmlEngine* engine, const QDir& output);
bool checkSpreadsheetPreview(QQmlEngine* engine, const QDir& output, int width);
}
