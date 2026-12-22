#pragma once

// Shared miniaudio configuration used privately inside `cutpro_audio`.
// Disable miniaudio's built-in file codecs/node-graph (FFmpeg LGPL handles decoding off-thread).
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
