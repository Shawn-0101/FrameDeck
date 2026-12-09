#pragma once
#include "model.h"
#include <QJsonObject>

// Project file (.fdproj) = JSON of the whole Timeline, with a "version" field.
// Every field of model.h is stored; unknown fields are ignored and missing fields keep the
// model defaults, so older files still open.
QJsonObject toJson(const Timeline& tl);
bool fromJson(const QJsonObject& o, Timeline& tl, QString* error);

// Writes atomically (QSaveFile), so a crash never leaves half a project file.
bool saveProject(const Timeline& tl, const QString& path, QString* error);
bool loadProject(const QString& path, Timeline& tl, QString* error);
