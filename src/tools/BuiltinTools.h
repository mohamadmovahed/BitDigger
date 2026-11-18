// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "plugin_api/BitDiggerPlugin.h"

namespace bd {

/// Adds the tools that ship inside BitDigger.
void registerBuiltinTools(ToolSink& sink);

} // namespace bd
