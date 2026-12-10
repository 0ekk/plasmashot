#pragma once

namespace hyprcapture::ui { class SessionLockGuard; }

namespace hyprcapture::plasma {
int runResultHelper(int imageFd, int controlFd, ui::SessionLockGuard &guard);
}
