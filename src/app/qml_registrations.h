#pragma once

#include "app_workspace.h"
#include "viewport/video_viewport_item.h"

#include <QtQml/qqmlregistration.h>

namespace cutpro::app::qml_bridge {

struct VideoViewportForeign {
    Q_GADGET
    QML_FOREIGN(cutpro::app::VideoViewportItem)
    QML_NAMED_ELEMENT(VideoViewportItem)
};

struct AppWorkspaceForeign {
    Q_GADGET
    QML_FOREIGN(cutpro::app::AppWorkspace)
    QML_ANONYMOUS
};

} // namespace cutpro::app::qml_bridge
