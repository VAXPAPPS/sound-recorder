#pragma once
/// @file recorder_app.hpp
/// @brief VAXP Sound Recorder — Sovereign ENKI reactive studio audio recorder root widget.

#include "enki/tree/widget.hpp"
#include "enki/state/state.hpp"

#include <memory>
#include <string_view>

namespace vrec {

class RecorderApp : public enki::StatefulWidget {
public:
    RecorderApp() : StatefulWidget(enki::Key::string("vrec_root")) {}

    [[nodiscard]] std::unique_ptr<enki::State> createState() override;
    [[nodiscard]] std::string_view typeName() const override { return "RecorderApp"; }
};

} // namespace vrec

