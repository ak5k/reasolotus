#include "reasolotus.h"

#include <stdio.h>

#include <WDL/wdltypes.h>

#define REAPERAPI_IMPLEMENT
#include <reaper_plugin_functions.h>

#define REQUIRED_API(name) {(void**)&name, #name, false}

#define OPTIONAL_API(name) {(void**)&name, #name, true}

struct ApiImport
{
    void** pointer;
    const char* name;
    bool isOptional;
};

static void ReportMissingFunction(const char* name)
{
    char message[256] = "";
    snprintf(
        message,
        sizeof(message),
        "ReaSolotus is not loaded: this version of REAPER doesn't have the API function \"%s\".\n",
        name
    );
    if (ShowConsoleMsg)
        ShowConsoleMsg(message);
    else
        fputs(message, stderr);
}

static bool LoadApi(void* (*getFunction)(const char*))
{
    if (!getFunction)
        return false;

    // reaperapi-funcs.sh reports functions that are missing here.
    const ApiImport imports[] = {
        REQUIRED_API(ShowConsoleMsg), // first, so that it can report the others
        REQUIRED_API(CountTracks),
        REQUIRED_API(CreateTrackSend),
        REQUIRED_API(EnumProjects),
        REQUIRED_API(GetExtState),
        REQUIRED_API(GetMasterTrack),
        REQUIRED_API(GetMediaTrackInfo_Value),
        REQUIRED_API(GetNumTracks),
        REQUIRED_API(GetParentTrack),
        REQUIRED_API(GetProjExtState),
        REQUIRED_API(GetSetMediaTrackInfo_String),
        OPTIONAL_API(GetSetTrackSendInfo_String), // since REAPER 5.975
        REQUIRED_API(GetTrack),
        REQUIRED_API(GetTrackGUID),
        REQUIRED_API(GetTrackNumSends),
        REQUIRED_API(GetTrackSendInfo_Value),
        REQUIRED_API(GetTrackState),
        REQUIRED_API(InsertTrackAtIndex),
        REQUIRED_API(PreventUIRefresh),
        REQUIRED_API(RemoveTrackSend),
        REQUIRED_API(ReorderSelectedTracks),
        REQUIRED_API(SetExtState),
        REQUIRED_API(SetMediaTrackInfo_Value),
        REQUIRED_API(SetOnlyTrackSelected),
        REQUIRED_API(SetProjExtState),
        REQUIRED_API(SetTrackSelected),
        REQUIRED_API(SetTrackSendInfo_Value),
        REQUIRED_API(Undo_BeginBlock),
        REQUIRED_API(Undo_EndBlock),
        REQUIRED_API(get_config_var),
        REQUIRED_API(guidToString),
        REQUIRED_API(plugin_register),
        REQUIRED_API(stringToGuid),
    };

    for (const ApiImport& import : imports)
    {
        *import.pointer = getFunction(import.name);
        if (!*import.pointer && !import.isOptional)
        {
            ReportMissingFunction(import.name);
            return false;
        }
    }
    return true;
}

extern "C"
{
    REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* rec)
    {
        if (!rec)
        {
            reasolotus::Unregister();
            return 0;
        }

        // Stays loaded but idle when it can't start: REAPER 7.86 crashes on quit after an entry point returned 0.
        if (rec->caller_version == REAPER_PLUGIN_VERSION && LoadApi(rec->GetFunc))
            reasolotus::Register();
        return 1;
    }
}
