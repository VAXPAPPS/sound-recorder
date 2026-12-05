/// @file main.cpp
/// @brief VAXP Sound Recorder entry point.

#include "enki/app/app.hpp"
#include "enki/rendering/color.hpp"
#include "ui/recorder_app.hpp"

#include <memory>

int main(int, char*[]) {
    enki::AppConfig config;
    config.title       = "Sound Recorder";
    config.app_id      = "org.vaxp.sound-recorder";
    config.width       = 1060;
    config.height      = 700;
    config.enable_csd  = true;
    config.enable_blur = true;
    config.clear_color = enki::Colors::Transparent;

    return enki::runApp(std::make_shared<vrec::RecorderApp>(), config);
}

