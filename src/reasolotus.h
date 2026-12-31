#pragma once

namespace reasolotus
{

// Adds the actions and the control surface to REAPER, unless another copy of the plugin has done it. The API functions
// have to be loaded.
void Register();

// Removes them, and does nothing when they are not there.
void Unregister();

} // namespace reasolotus
