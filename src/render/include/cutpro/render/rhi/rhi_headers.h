#pragma once

// Isolates QtGui RHI headers so CutPro targets compile cleanly under MSVC `/W4 /permissive-`.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4127)
#endif
#include <rhi/qrhi.h>
#include <rhi/qshader.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
