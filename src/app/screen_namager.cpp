/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "screen_manager.h"

#include "camera_screen.h"
#include "gallery_screen.h"

namespace app {
namespace {

void flush_requested_page_async(void* user_data) {
    auto* manager = static_cast<ScreenManager*>(user_data);
    if (manager) {
        manager->flush_requested_page();
    }
}

void current_page_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* manager = static_cast<ScreenManager*>(lv_observer_get_target(observer));
    if (!manager) {
        return;
    }
    manager->request_page(static_cast<model::AppPage>(lv_subject_get_int(subject)));
}

} // namespace

ScreenManager::ScreenManager(viewmodel::BaseViewModel& view_model, AssetManager& assets,
                             capture::CameraController& camera)
    : view_model_(view_model), assets_(assets), camera_(camera) {}

ScreenManager::~ScreenManager() {
    lv_async_call_cancel(flush_requested_page_async, this);
    if (page_observer_) {
        lv_observer_remove(page_observer_);
        page_observer_ = nullptr;
    }
    current_screen_.reset();
}

void ScreenManager::start() {
    if (page_observer_) {
        return;
    }
    // Fires once immediately with the current page, which loads the first screen.
    page_observer_ = lv_subject_add_observer_with_target(view_model_.current_page_subject(),
                                                         current_page_observer,
                                                         this,
                                                         nullptr);
}

void ScreenManager::request_page(model::AppPage page) {
    requested_page_ = page;
    if (page_switch_scheduled_) {
        return;
    }
    page_switch_scheduled_ = lv_async_call(flush_requested_page_async, this) == LV_RESULT_OK;
}

void ScreenManager::flush_requested_page() {
    page_switch_scheduled_ = false;
    if (has_loaded_page_ && requested_page_ == loaded_page_) {
        return;
    }
    // The new page is built and shown before the old one is destroyed (LVGL must never lose
    // its active screen). Only the camera page opens the sensor and there is one, so a
    // switch never has two pages holding it.
    if (requested_page_ == model::AppPage::Gallery) {
        load_screen(std::make_unique<screen::GalleryScreen>(view_model_, assets_, camera_));
    } else {
        load_screen(std::make_unique<screen::CameraScreen>(view_model_, assets_, camera_));
    }
    loaded_page_ = requested_page_;
    has_loaded_page_ = true;
}

lv_obj_t* ScreenManager::current_screen() const {
    return current_screen_ ? current_screen_->root() : nullptr;
}

void ScreenManager::load_screen(std::unique_ptr<screen::BaseScreen> next_screen) {
    if (!next_screen || !next_screen->root()) {
        return;
    }
    lv_screen_load(next_screen->root());
    current_screen_ = std::move(next_screen);
}

bool ScreenManager::dispatch_key(uint32_t key, bool long_pressed) {
    return current_screen_ && current_screen_->on_key(key, long_pressed);
}

void ScreenManager::dispatch_key_release(uint32_t key) {
    if (current_screen_) current_screen_->on_key_release(key);
}

void ScreenManager::tick() {
    if (current_screen_) current_screen_->tick();
}

} // namespace app
