// SPDX-License-Identifier: GPL-3.0-or-later
// Salvor's own log. It lives in the app's data folder (or beside a portable copy),
// never on a drive being recovered.
#pragma once

#include <QString>

namespace AppLog {

QString folder();
QString file();
void setDebug(bool on);
void write(const QString &line);
// Requests and replies, only when Settings → Logging → Debug detail is on.
void debug(const QString &line);

} // namespace AppLog
