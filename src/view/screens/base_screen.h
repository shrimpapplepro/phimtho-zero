/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_viewmodel.h"
#include "lvgl.h"

#include <cstdint>

namespace app {
class AssetManager;
}

namespace screen {

/// A full-screen page (320x170, no title or nav bar: the camera needs every pixel).
class BaseScreen {
public:
    BaseScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    virtual ~BaseScreen();

    BaseScreen(const BaseScreen&) = delete;
    BaseScreen& operator=(const BaseScreen&) = delete;

    void init();
    lv_obj_t* root() const;

    /// Keys the app-wide shortcuts did not take. Return true when handled.
    virtual bool on_key(uint32_t key, bool long_pressed) { (void)key; (void)long_pressed; return false; }
    virtual void on_key_release(uint32_t key) { (void)key; }
    /// Called from the main loop, about every 5 ms.
    virtual void tick() {}

protected:
    virtual void build_content(lv_obj_t* content) = 0;

    viewmodel::BaseViewModel& view_model();
    app::AssetManager& assets();

private:
    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    lv_obj_t* root_{nullptr};
};

} // namespace screen
