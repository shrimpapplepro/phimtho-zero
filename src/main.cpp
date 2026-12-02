/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"

#include <cstdio>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

int main() {
    // One camera app at a time: a second copy (APPLaunch can start two on a double press)
    // would only fail to acquire the sensor and fight the first for the screen.
    const int lock_fd = open("/tmp/phimtho.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0666);
    if (lock_fd >= 0 && flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        std::fprintf(stderr, "phimtho is already running\n");
        return 0;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);  // the log reaches a file or journal line by line
    app::Application application;
    return application.run();
}
