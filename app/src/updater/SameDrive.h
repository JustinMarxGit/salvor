// SPDX-License-Identifier: GPL-3.0-or-later
// Which whole drives a folder or a source lies on, so that Salvor never saves anything
// of its own (an update, say) onto a drive it is recovering from: safety rule 4.
#pragma once

#include <QSet>
#include <QString>
#include <QStringList>

namespace SameDrive {

// Whole drives by the system's own name: "sda" or "nvme0n1" on Linux, "PhysicalDrive0"
// on Windows. A folder on an encrypted or LVM volume gives the drives under it. Empty
// when the folder isn't on a local drive (a network share, say) or it can't be told.
QSet<QString> drivesOfFolder(const QString &folder);

// The drives a source is, or is a part of: /dev/sdb1 gives sdb, \\.\D: gives the
// drives holding D:. Empty for image files, which aren't drives.
QSet<QString> drivesOfSource(const QString &source);

// The first of the sources that shares a drive with the folder; empty if none does.
QString sourceUnder(const QString &folder, const QStringList &sources);

} // namespace SameDrive
