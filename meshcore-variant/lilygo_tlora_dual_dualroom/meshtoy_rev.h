#pragma once

// Single source of truth for this toy's revision. The MeshToys marker
// (meshtoy_marker.cpp), the dashboard FW_REV (meshtoy_web.cpp), the
// Improv device-info version (rc_serial.cpp) and the admin CLI `ver`
// reply (room_core.cpp) all derive from this define, so they cannot
// drift apart. Bump here only.
#define MESHTOY_FW_REV "0.1.0"
