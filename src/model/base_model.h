/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

namespace model {

enum class AppPage {
    Camera  = 0,
    Gallery = 1,
};

class BaseModel {
public:
    const char* app_title() const;
    bool dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();
    AppPage current_page() const;
    void set_current_page(AppPage page);

private:
    bool dark_mode_ = true;  // a viewfinder reads best on black
    AppPage current_page_ = AppPage::Camera;
};

} // namespace model
