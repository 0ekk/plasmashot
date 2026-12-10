#pragma once

namespace plasmashot::ui { class SessionLockGuard; }

namespace plasmashot::plasma {
int runResultHelper(int imageFd, int controlFd, ui::SessionLockGuard &guard);
}
