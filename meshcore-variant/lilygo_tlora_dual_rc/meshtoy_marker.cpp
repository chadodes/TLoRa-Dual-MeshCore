#include <Arduino.h>
#include "meshtoy_rev.h"

// MeshToys identity marker (MeshToys SPEC v0.1, section 4.1): a string
// embedded in the app image so a MeshToys base can identify which toy
// (and which revision) sits in an app slot or in the on-board store,
// without booting it. Compiled ONLY into the companion toy env (via its
// build_src_filter), so the stock MeshCore builds never carry it.
// meshtoyWebBegin() references meshtoyMarker() so the linker keeps it.
extern const char kMeshToyMarker[] __attribute__((used)) =
    "meshtoy:multipass-repeater-companion rev:" MESHTOY_FW_REV;

const char *meshtoyMarker() { return kMeshToyMarker; }
