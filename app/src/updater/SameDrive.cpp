// SPDX-License-Identifier: GPL-3.0-or-later
#include "SameDrive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#if defined(Q_OS_WIN)
#include <qt_windows.h>
#include <winioctl.h>
#else
#include <sys/stat.h>
#include <sys/sysmacros.h>
#endif

namespace {

#if defined(Q_OS_WIN)

// The physical drives a volume sits on (more than one for a spanned volume).
QSet<QString> drivesOfVolume(const QString &volume)
{
    QSet<QString> drives;
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(volume.utf16()), 0,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return drives;
    union {
        VOLUME_DISK_EXTENTS extents;
        BYTE bytes[sizeof(VOLUME_DISK_EXTENTS) + 32 * sizeof(DISK_EXTENT)];
    } buffer;
    DWORD returned = 0;
    if (DeviceIoControl(handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &buffer, sizeof(buffer),
                        &returned, nullptr)) {
        // Extents is declared with one element; the rest follow it in the buffer.
        const DISK_EXTENT *extents = buffer.extents.Extents;
        for (DWORD i = 0; i < buffer.extents.NumberOfDiskExtents && i < 32; ++i)
            drives.insert(QStringLiteral("PhysicalDrive%1").arg(extents[i].DiskNumber));
    }
    CloseHandle(handle);
    return drives;
}

#else

// A block device's sysfs folder, followed down to whole drives: a partition's parent,
// and for device-mapper (LUKS, LVM) and md RAID the devices listed under slaves/.
QSet<QString> drivesUnder(const QString &sysfsFolder, int depth = 0)
{
    QSet<QString> drives;
    QDir dir(sysfsFolder);
    if (sysfsFolder.isEmpty() || depth > 8)
        return drives;
    if (QFile::exists(dir.filePath(QStringLiteral("partition"))))
        dir.cdUp();
    const QDir slaves(dir.filePath(QStringLiteral("slaves")));
    const QStringList under = slaves.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    if (under.isEmpty()) {
        drives.insert(dir.dirName());
        return drives;
    }
    for (const QString &name : under)
        drives += drivesUnder(QFileInfo(slaves.filePath(name)).canonicalFilePath(), depth + 1);
    return drives;
}

QSet<QString> drivesOfDevice(dev_t device)
{
    if (major(device) == 0)
        return {};
    const QString link = QStringLiteral("/sys/dev/block/%1:%2").arg(major(device)).arg(minor(device));
    return drivesUnder(QFileInfo(link).canonicalFilePath());
}

QSet<QString> drivesOfBlockFile(const QString &path)
{
    struct stat info;
    if (::stat(QFile::encodeName(path).constData(), &info) != 0 || !S_ISBLK(info.st_mode))
        return {};
    return drivesOfDevice(info.st_rdev);
}

// /proc/self/mountinfo writes a space in a path as \040.
QString unescapeMountPath(const QByteArray &field)
{
    QByteArray out;
    for (int i = 0; i < field.size(); ++i) {
        if (field[i] == '\\' && i + 3 < field.size()) {
            bool ok = false;
            const int code = field.mid(i + 1, 3).toInt(&ok, 8);
            if (ok) {
                out.append(char(code));
                i += 3;
                continue;
            }
        }
        out.append(field[i]);
    }
    return QFile::decodeName(out);
}

// The device a path's filesystem was mounted from, for filesystems such as btrfs whose
// files don't carry the device's number.
QString mountSource(const QString &path)
{
    QFile file(QStringLiteral("/proc/self/mountinfo"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QString best;
    QString source;
    for (const QByteArray &line : file.readAll().split('\n')) {
        const QList<QByteArray> fields = line.split(' ');
        const int dash = fields.indexOf("-");
        if (fields.size() < 5 || dash < 0 || dash + 2 >= fields.size())
            continue;
        const QString mountPoint = unescapeMountPath(fields[4]);
        const bool inside = path == mountPoint || mountPoint == QStringLiteral("/")
                            || path.startsWith(mountPoint + QLatin1Char('/'));
        if (inside && mountPoint.size() >= best.size()) {
            best = mountPoint;
            source = unescapeMountPath(fields[dash + 2]);
        }
    }
    return source;
}

#endif

// A folder that doesn't exist yet will be made inside its nearest existing parent.
QString existingFolder(const QString &folder)
{
    QFileInfo info(QDir::cleanPath(QDir(folder).absolutePath()));
    while (!info.exists() && !info.isRoot() && info.absoluteFilePath() != info.absolutePath())
        info = QFileInfo(info.absolutePath());
    return info.canonicalFilePath();
}

} // namespace

namespace SameDrive {

QSet<QString> drivesOfFolder(const QString &folder)
{
    const QString path = existingFolder(folder);
    if (path.isEmpty())
        return {};
#if defined(Q_OS_WIN)
    wchar_t volumePath[MAX_PATH];
    wchar_t volumeName[64];
    const QString native = QDir::toNativeSeparators(path);
    if (!GetVolumePathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), volumePath, MAX_PATH)
        || !GetVolumeNameForVolumeMountPointW(volumePath, volumeName, 64))
        return {};
    // \\?\Volume{...}\ names the volume's root; without the last backslash, the volume.
    QString volume = QString::fromWCharArray(volumeName);
    if (volume.endsWith(QLatin1Char('\\')))
        volume.chop(1);
    return drivesOfVolume(volume);
#else
    struct stat info;
    if (::stat(QFile::encodeName(path).constData(), &info) == 0 && major(info.st_dev) != 0)
        return drivesOfDevice(info.st_dev);
    const QString source = mountSource(path);
    return source.startsWith(QLatin1Char('/')) ? drivesOfBlockFile(source) : QSet<QString>();
#endif
}

QSet<QString> drivesOfSource(const QString &source)
{
#if defined(Q_OS_WIN)
    static const QString physical = QStringLiteral("\\\\.\\PhysicalDrive");
    if (source.startsWith(physical, Qt::CaseInsensitive)) {
        bool ok = false;
        const uint number = source.mid(physical.size()).toUInt(&ok);
        return ok ? QSet<QString>{QStringLiteral("PhysicalDrive%1").arg(number)} : QSet<QString>();
    }
    if (source.startsWith(QStringLiteral("\\\\.\\")))
        return drivesOfVolume(source);
    return {};
#else
    return drivesOfBlockFile(source);
#endif
}

QString sourceUnder(const QString &folder, const QStringList &sources)
{
    QSet<QString> folderDrives;
    bool looked = false;
    for (const QString &source : sources) {
        const QSet<QString> drives = drivesOfSource(source);
        if (drives.isEmpty())
            continue;
        if (!looked) {
            folderDrives = drivesOfFolder(folder);
            looked = true;
        }
        if (folderDrives.intersects(drives))
            return source;
    }
    return {};
}

} // namespace SameDrive
