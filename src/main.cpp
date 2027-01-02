#include <load_reaper_api.h>

#include "reasolotus.h"

extern "C"
{
REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* rec)
{
    if (!rec)
    {
        reasolotus::Unregister();
        return 0;
    }

    // GetSetTrackSendInfo_String exists since REAPER 5.975.
    // Stays loaded but idle when it can't start: REAPER 7.86 crashes on quit after an entry point returned 0.
    if (rec->caller_version == REAPER_PLUGIN_VERSION
        && LoadReaperApi("ReaSolotus", rec->GetFunc, {"GetSetTrackSendInfo_String"}))
    {
        reasolotus::Register();
    }
    return 1;
}
}
