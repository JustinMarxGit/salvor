// SPDX-License-Identifier: GPL-3.0-or-later
// The Windows taskbar. Salvor's windows belong to one app, Salvor.Salvor, whichever
// app-<version> folder they run from; and pinning one pins the launcher, not a version
// folder that an update will later remove (docs/updates.md).
#pragma once

class QWindow;

namespace WindowsShell {

// Before any window: the ID the taskbar groups Salvor's windows by. Inno Setup gives
// the Start menu shortcut the same one.
void setAppId();
// Under the launcher, a pinned window starts the launcher.
void setRelaunch(QWindow *window);

} // namespace WindowsShell
