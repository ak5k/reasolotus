#include "reasolotus.h"

#include <algorithm>
#include <limits>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <vector>

#include <WDL/wdltypes.h>

#include <reaper_plugin_functions.h>

#include "configvar.h"

#define EXTNAME "ReaSolotus"

namespace reasolotus
{
class ReaSolotus;

// A send that the plugin muted because its source track is muted. The project stores a list of them as
//   {source}:{target},0,;{source}:{target},1,;#
// Version 0.3.0 wrote {source}:{target},{target},;# without the indices, and it ignores them.
struct MutedSend
{
    GUID source;
    GUID target;
    int index; // among the sends from this source to this target, or -1 for the first muted one
};

enum
{
    TRACK_MUTED = 8, // as in GetTrackState()
    TRACK_SOLOED = 16,
    GUID_LENGTH = 38
};

struct ReaSolotusState
{
    int commandId{-1};
    int initCommandId{-1};
    int enabled{0};
    // REAPER calls the plugin back from inside its API functions. Everything runs on its main thread, so this is enough
    // to ignore those calls.
    bool isBusy{false};
    std::vector<MutedSend> mutedSends{}; // of listProject
    ReaProject* listProject{};           // null when the list has to be loaded
    std::string listText{};
    bool hasDamagedList{false}; // which the user doesn't know yet
    ReaSolotus* csurf{};
};

ReaSolotusState* state{};

// from SWS/SNM extension
/******************************************************************************
/ SnM_Util.cpp
/
/ Copyright (c) 2012 and later Jeffos
/
/
/ Permission is hereby granted, free of charge, to any person obtaining a copy
/ of this software and associated documentation files (the "Software"), to deal
/ in the Software without restriction, including without limitation the rights
to / use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies / of the Software, and to permit persons to whom the Software is
furnished to / do so, subject to the following conditions:
/
/ The above copyright notice and this permission notice shall be included in all
/ copies or substantial portions of the Software.
/
/ THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
/ EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
/ OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
/ NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
/ HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
/ WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
/ FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
/ OTHER DEALINGS IN THE SOFTWARE.
/
******************************************************************************/
bool SNM_SetIntConfigVar(const char* varName, const int newValue)
{
    if (!strcmp(varName, "vzoom2"))
    { // set both vzoom3 and vzoom2 (below)
        ConfigVar<float>("vzoom3").try_set(static_cast<float>(newValue));
    }
    if (ConfigVar<int>(varName).try_set(newValue))
        return true;
    if (ConfigVar<char> cv{varName})
    {
        if (newValue > std::numeric_limits<char>::max() || newValue < std::numeric_limits<char>::min())
            return false;

        *cv = newValue;
        return true;
    }

    return false;
}

// ****************************************************************************
// end SnM_Util.cpp

bool HasSend(MediaTrack* src, MediaTrack* dst)
{
    bool res = false;
    for (int i = 0; i < GetTrackNumSends(src, 0); i++)
    {
        auto* p = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(src, 0, i, "P_DESTTRACK");
        if (p == dst)
        {
            res = true;
            break;
        }
    }
    return res;
}

static bool IsSameGuid(const GUID* a, const GUID* b)
{
    return !memcmp(a, b, sizeof(GUID));
}

// Null stands for the active project, as in REAPER's API.
MediaTrack* FindTrackByStoredGuid(ReaProject* project, const char* extStateKey)
{
    char storedText[64] = "";
    GetProjExtState(project, EXTNAME, extStateKey, storedText, sizeof(storedText));
    if (!storedText[0])
        return nullptr;

    GUID storedGuid = {};
    stringToGuid(storedText, &storedGuid);
    int trackCount = CountTracks(project);
    for (int i = 0; i < trackCount; i++)
    {
        MediaTrack* track = GetTrack(project, i);
        if (IsSameGuid(GetTrackGUID(track), &storedGuid))
            return track;
    }

    return nullptr;
}

MediaTrack* GetMixbus(ReaProject* project)
{
    return FindTrackByStoredGuid(project, "Mix");
}

MediaTrack* GetSolobus(ReaProject* project)
{
    return FindTrackByStoredGuid(project, "Solo");
}

// Adds the bus above the other tracks of the active project.
static MediaTrack* CreateBus(const char* name, bool sendsToMaster)
{
    InsertTrackAtIndex(GetNumTracks(), false);
    MediaTrack* bus = GetTrack(nullptr, GetNumTracks() - 1);
    GetSetMediaTrackInfo_String(bus, "P_NAME", (char*)name, true);
    SetMediaTrackInfo_Value(bus, "B_MAINSEND", sendsToMaster);
    SetMediaTrackInfo_Value(bus, "B_SOLO_DEFEAT", 1);

    SetOnlyTrackSelected(bus);
    ReorderSelectedTracks(0, 0);
    SetTrackSelected(bus, false);

    char guidText[64] = "";
    guidToString(GetTrackGUID(bus), guidText);
    SetProjExtState(nullptr, EXTNAME, name, guidText);
    return bus;
}

int BuildSourceChannelSpec(int channelCount)
{
    int sourceChannelSpec = 0;

    if (channelCount <= 0)
        return sourceChannelSpec;

    if (channelCount == 1)
        sourceChannelSpec = 1;
    else if (channelCount > 2)
        sourceChannelSpec = channelCount / 2;

    return sourceChannelSpec;
}

void SanitizeSendToBus(MediaTrack* sendTrack, MediaTrack* receiveBus)
{
    if (sendTrack == nullptr || receiveBus == nullptr)
        return;

    int sendCount = GetTrackNumSends(sendTrack, 0);
    for (int sendIdx = 0; sendIdx < sendCount; sendIdx++)
    {
        MediaTrack* sendDst = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(sendTrack, 0, sendIdx, "P_DESTTRACK");
        if (sendDst != receiveBus)
            continue;

        int trackChannels = (int)GetMediaTrackInfo_Value(sendTrack, "I_NCHAN");
        int busChannels = (int)GetMediaTrackInfo_Value(receiveBus, "I_NCHAN");
        int sendChannelCount = std::min(trackChannels, busChannels);

        if (sendChannelCount <= 0)
            continue;

        if (sendChannelCount > 1 && (sendChannelCount % 2) != 0)
            sendChannelCount--;

        int sourceChannelSpec = BuildSourceChannelSpec(sendChannelCount);

        SetTrackSendInfo_Value(sendTrack, 0, sendIdx, "I_SRCCHAN", sourceChannelSpec << 10);
        SetTrackSendInfo_Value(sendTrack, 0, sendIdx, "I_DSTCHAN", 0);
    }
}

void SanitizeAllSendsToBuses(MediaTrack* mixbus, MediaTrack* solobus)
{
    if (mixbus == nullptr || solobus == nullptr)
        return;

    for (int i = 0; i < GetNumTracks(); i++)
    {
        MediaTrack* tr = GetTrack(0, i);
        if (tr == nullptr)
            continue;

        SanitizeSendToBus(tr, mixbus);
        SanitizeSendToBus(tr, solobus);
    }
}

void SanitizeSoloBusChannels(MediaTrack* mixbus, MediaTrack* solobus)
{
    if (mixbus == nullptr || solobus == nullptr)
        return;

    int mixbusChannels = (int)GetMediaTrackInfo_Value(mixbus, "I_NCHAN");
    int solobusChannels = (int)GetMediaTrackInfo_Value(solobus, "I_NCHAN");

    if (mixbusChannels > 0 && solobusChannels != mixbusChannels)
        SetMediaTrackInfo_Value(solobus, "I_NCHAN", mixbusChannels);
}

void ConfigureSendChannels(int trackSendId, MediaTrack* sendTrack)
{
    if (trackSendId < 0)
        return;

    int sendNumChannels = (int)GetMediaTrackInfo_Value(sendTrack, "I_NCHAN");
    int sendChannelCount = sendNumChannels;

    if (sendChannelCount > 1 && (sendChannelCount % 2) != 0)
        sendChannelCount--;

    int sourceChannelSpec = BuildSourceChannelSpec(sendChannelCount);

    SetTrackSendInfo_Value(sendTrack, 0, trackSendId, "I_SRCCHAN", sourceChannelSpec << 10);
    SetTrackSendInfo_Value(sendTrack, 0, trackSendId, "I_DSTCHAN", 0);
}

int CreateManagedSend(MediaTrack* sendTrack, MediaTrack* receiveTrack)
{
    int trackSendId = CreateTrackSend(sendTrack, receiveTrack);
    ConfigureSendChannels(trackSendId, sendTrack);
    return trackSendId;
}

// The flags that GetTrackState() gives. A track counts as neither muted nor soloed while the plugin is off.
static int GetTrackFlags(MediaTrack* track)
{
    int flags = 0;
    GetTrackState(track, &flags);
    return state->enabled ? flags : 0;
}

// Monitors the soloed tracks, or Mix when there are none.
static void UpdateSolo(ReaProject* project)
{
    MediaTrack* mixbus = GetMixbus(project);
    MediaTrack* solobus = GetSolobus(project);
    if (!mixbus || !solobus)
        return;

    SanitizeSoloBusChannels(mixbus, solobus);

    bool isAnySoloed = false;
    int trackCount = CountTracks(project);
    for (int i = 0; i < trackCount && !isAnySoloed; i++)
    {
        MediaTrack* track = GetTrack(project, i);
        isAnySoloed = track != solobus && (GetTrackFlags(track) & TRACK_SOLOED) != 0;
    }

    int receiveCount = GetTrackNumSends(solobus, -1);
    for (int i = 0; i < receiveCount; i++)
    {
        MediaTrack* source = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(solobus, -1, i, "P_SRCTRACK");
        bool isMonitored = (GetTrackFlags(source) & TRACK_SOLOED) != 0 || (source == mixbus && !isAnySoloed);
        if (isMonitored)
            SanitizeSendToBus(source, solobus);
        bool isMuted = GetTrackSendInfo_Value(solobus, -1, i, "B_MUTE") != 0;
        if (isMuted == isMonitored)
            SetTrackSendInfo_Value(solobus, -1, i, "B_MUTE", !isMonitored);
    }
}

static bool IsMixMonitored(ReaProject* project)
{
    MediaTrack* mixbus = GetMixbus(project);
    MediaTrack* solobus = GetSolobus(project);
    int receiveCount = solobus ? GetTrackNumSends(solobus, -1) : 0;
    for (int i = 0; i < receiveCount; i++)
        if ((MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(solobus, -1, i, "P_SRCTRACK") == mixbus
            && GetTrackSendInfo_Value(solobus, -1, i, "B_MUTE") == 0)
            return true;
    return false;
}

static void StoreMutedSends(ReaProject* project)
{
    std::string& text = state->listText;
    text.clear();
    for (int i = 0; i < (int)state->mutedSends.size(); i++)
    {
        const MutedSend* send = &state->mutedSends[i];
        char source[64] = "";
        char target[64] = "";
        char index[16] = "";
        guidToString(&send->source, source);
        guidToString(&send->target, target);
        if (send->index >= 0)
            snprintf(index, sizeof(index), "%d,", send->index);
        text.append(source).append(":").append(target).append(",").append(index).append(";");
    }
    text += '#';
    SetProjExtState(project, EXTNAME, "mutedSends", text.c_str());
}

// Reads the list of a project, unless it is the one in memory.
static void LoadMutedSends(ReaProject* project)
{
    if (state->listProject == project)
        return;
    state->listProject = project;
    state->mutedSends.clear();

    std::string& text = state->listText;
    int size = BUFSIZ;
    do
    {
        size *= 2;
        text.assign(size, '\0');
        GetProjExtState(project, EXTNAME, "mutedSends", &text[0], size);
    } while ((int)strlen(text.c_str()) + 1 >= size);

    GUID source = {};
    bool hasSource = false;
    const char* position = text.c_str();
    while (*position && *position != '#')
    {
        int length = (int)strcspn(position, ":,;#");
        char separator = position[length];
        GUID guid = {};
        bool isGuid = length == GUID_LENGTH && position[0] == '{';
        if (isGuid)
        {
            char guidText[64] = "";
            memcpy(guidText, position, length);
            stringToGuid(guidText, &guid);
        }

        if (separator == ':')
        {
            source = guid;
            hasSource = isGuid;
        }
        else if (isGuid && hasSource)
            state->mutedSends.push_back({source, guid, -1});
        else if (position[0] >= '0' && position[0] <= '9' && !state->mutedSends.empty())
            state->mutedSends.back().index = (int)strtol(position, nullptr, 10);

        if (separator == ';')
            hasSource = false;
        position += length;
        if (separator && separator != '#')
            position++;
    }

    // The list ends with "#". Without it, the part that is readable stays.
    if (text[0] && *position != '#')
    {
        state->hasDamagedList = true;
        StoreMutedSends(project);
    }
}

static bool IsMutedSend(const MutedSend* send)
{
    for (int i = 0; i < (int)state->mutedSends.size(); i++)
        if (IsSameGuid(&state->mutedSends[i].source, &send->source)
            && IsSameGuid(&state->mutedSends[i].target, &send->target)
            && state->mutedSends[i].index == send->index)
            return true;
    return false;
}

static MutedSend GetMutedSend(MediaTrack* track, int sendIndex)
{
    MediaTrack* target = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(track, 0, sendIndex, "P_DESTTRACK");
    MutedSend send = {*GetTrackGUID(track), *GetTrackGUID(target), 0};
    for (int i = 0; i < sendIndex; i++)
        if ((MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(track, 0, i, "P_DESTTRACK") == target)
            send.index++;
    return send;
}

// Whether unmuting the track also unmutes this send of it.
static bool IsMutedByPlugin(MediaTrack* track, int sendIndex)
{
    LoadMutedSends(EnumProjects(-1, nullptr, 0));
    MutedSend send = GetMutedSend(track, sendIndex);
    if (IsMutedSend(&send))
        return true;
    send.index = -1;
    return IsMutedSend(&send);
}

// Mutes the sends of a track except the ones to Solo, and remembers which ones.
static void MuteSends(ReaProject* project, MediaTrack* track, MediaTrack* solobus)
{
    LoadMutedSends(project);
    bool isChanged = false;
    int count = GetTrackNumSends(track, 0);
    for (int i = 0; i < count; i++)
    {
        MediaTrack* target = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(track, 0, i, "P_DESTTRACK");
        if (target == solobus || GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0)
            continue;

        MutedSend send = GetMutedSend(track, i);
        SetTrackSendInfo_Value(track, 0, i, "B_MUTE", 1);
        if (IsMutedSend(&send)) // the user unmuted only the send
            continue;
        state->mutedSends.push_back(send);
        isChanged = true;
    }
    if (isChanged)
        StoreMutedSends(project);
}

static void UnmuteSend(MediaTrack* track, const MutedSend* send)
{
    int index = 0;
    int lastMuted = -1;
    int count = GetTrackNumSends(track, 0);
    for (int i = 0; i < count; i++)
    {
        MediaTrack* target = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(track, 0, i, "P_DESTTRACK");
        if (!IsSameGuid(GetTrackGUID(target), &send->target))
            continue;
        bool isMuted = GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0;
        if (send->index < 0 ? isMuted : send->index == index)
        {
            SetTrackSendInfo_Value(track, 0, i, "B_MUTE", 0);
            return;
        }
        if (isMuted)
            lastMuted = i;
        index++;
    }

    // The user removed another send to the same target since then.
    if (lastMuted >= 0)
        SetTrackSendInfo_Value(track, 0, lastMuted, "B_MUTE", 0);
}

// Unmutes the sends that MuteSends() muted.
static void RestoreSends(ReaProject* project, MediaTrack* track)
{
    LoadMutedSends(project);
    bool isChanged = false;
    for (int i = (int)state->mutedSends.size() - 1; i >= 0; i--)
    {
        if (!IsSameGuid(&state->mutedSends[i].source, GetTrackGUID(track)))
            continue;
        UnmuteSend(track, &state->mutedSends[i]);
        state->mutedSends.erase(state->mutedSends.begin() + i);
        isChanged = true;
    }
    if (isChanged)
        StoreMutedSends(project);
}

// Brings the sends in line with the muted and soloed tracks.
static void UpdateProject(ReaProject* project)
{
    MediaTrack* solobus = GetSolobus(project);
    PreventUIRefresh(1);
    state->listProject = nullptr;
    int trackCount = CountTracks(project);
    for (int i = 0; i < trackCount; i++)
    {
        MediaTrack* track = GetTrack(project, i);
        if (!(GetTrackFlags(track) & TRACK_MUTED))
            RestoreSends(project, track);
        else if (solobus)
            MuteSends(project, track, solobus);
    }
    UpdateSolo(project);
    PreventUIRefresh(-1);
}

// Whether a track already has a send that does what its parent send does.
static bool HasReplacedParentSend(MediaTrack* track, MediaTrack* target, bool isTargetMix)
{
    int sendCount = GetTrackNumSends(track, 0);
    for (int i = 0; i < sendCount; i++)
    {
        if ((MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(track, 0, i, "P_DESTTRACK") != target)
            continue;
        if (GetTrackSendInfo_Value(track, 0, i, "D_VOL") <= 0)
            continue;
        if (GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0 && !IsMutedByPlugin(track, i))
            continue;
        // Init resets the channels of every send to Mix. The others can be sidechains, or only send MIDI (-1).
        int sourceChannels = (int)GetTrackSendInfo_Value(track, 0, i, "I_SRCCHAN");
        bool isMono = sourceChannels >> 10 == 1;
        bool isMainInput = GetTrackSendInfo_Value(track, 0, i, "I_DSTCHAN") == 0;
        if (isTargetMix || (sourceChannels >= 0 && (sourceChannels & 1023) == 0 && !isMono && isMainInput))
            return true;
    }
    return false;
}

static bool HasOutputBesidesSolo(MediaTrack* track, MediaTrack* solobus)
{
    if (GetMediaTrackInfo_Value(track, "B_MAINSEND") > 0 || GetTrackNumSends(track, 1) > 0)
        return true;
    int sendCount = GetTrackNumSends(track, 0);
    for (int i = 0; i < sendCount; i++)
        if ((MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(track, 0, i, "P_DESTTRACK") != solobus)
            return true;
    return false;
}

// Appends a line with the number and the name of a track in the active project.
static void AppendTrack(std::string* list, int index)
{
    int flags = 0;
    const char* name = GetTrackState(GetTrack(nullptr, index), &flags);
    list->append(std::to_string(index + 1)).append(" ").append(name ? name : "").append("\n");
}

static void Organize(MediaTrack* mixbus, MediaTrack* solobus, bool isMixNew, bool isMixReplaced)
{
    bool folderFound = false;
    int trackCount = GetNumTracks();
    std::string unroutedTracks;

    for (int i = 0; i < trackCount; i++)
    {
        MediaTrack* tr = GetTrack(0, i);

        if (GetTrackNumSends(tr, 1) > 0)
            SetMediaTrackInfo_Value(tr, "B_SOLO_DEFEAT", 1);

        if (!HasSend(tr, solobus) && tr != solobus)
        {
            int j = CreateManagedSend(tr, solobus);
            SetTrackSendInfo_Value(tr, 0, j, "B_MUTE", (tr == mixbus) ? 0 : 1);
            SetTrackSendInfo_Value(tr, 0, j, "I_SENDMODE", 3);
        }

        MediaTrack* parent = GetParentTrack(tr);

        if (tr != mixbus && tr != solobus)
        {
            // A track that sends to Mix from an earlier Init has no parent send anymore.
            MediaTrack* target = parent != nullptr && parent != solobus ? parent : mixbus;
            bool hasParentSend = GetMediaTrackInfo_Value(tr, "B_MAINSEND") > 0;
            bool hasOutput = hasParentSend || HasSend(tr, mixbus);
            // The sends to the old Mix are gone together with it.
            if (isMixReplaced && !HasOutputBesidesSolo(tr, solobus))
                hasOutput = true;
            if (hasParentSend ? !HasReplacedParentSend(tr, target, target == mixbus)
                              : hasOutput && !HasSend(tr, target))
                CreateManagedSend(tr, target);
            if (isMixNew && !hasOutput)
                AppendTrack(&unroutedTracks, i);

            for (int j = GetTrackNumSends(tr, 0) - 1; j >= 0 && target != mixbus; j--)
            {
                MediaTrack* dst = (MediaTrack*)(uintptr_t)GetTrackSendInfo_Value(tr, 0, j, "P_DESTTRACK");
                if (dst == mixbus)
                    RemoveTrackSend(tr, 0, j);
            }
        }

        if (parent != nullptr)
            folderFound = true;

        if (tr != solobus)
            SetMediaTrackInfo_Value(tr, "B_MAINSEND", 0);
    }

    // Only now, since a folder that is closed too early hides the parent of the tracks in it.
    for (int i = 0; i < trackCount && folderFound; i++)
        SetMediaTrackInfo_Value(GetTrack(0, i), "I_FOLDERDEPTH", 0);

    SetMediaTrackInfo_Value(mixbus, "B_SOLO_DEFEAT", 1);
    SetMediaTrackInfo_Value(solobus, "B_SOLO_DEFEAT", 1);

    if (folderFound)
        ShowConsoleMsg("ReaSolotus: Folders not supported. Use sends instead. \n");
    if (!unroutedTracks.empty())
    {
        ShowConsoleMsg(
            "ReaSolotus: These tracks have no parent send, and get no send to Mix. Add one if you need it:\n"
        );
        ShowConsoleMsg(unroutedTracks.c_str());
    }

    SNM_SetIntConfigVar("soloip", 0);
}

static void Toggle()
{
    state->enabled = !state->enabled;
    SetExtState(EXTNAME, "enabled", state->enabled ? "1" : "0", true);
    for (int i = 0; ReaProject* project = EnumProjects(i, nullptr, 0); i++)
        UpdateProject(project);

    if (state->enabled && (!GetMixbus(nullptr) || !GetSolobus(nullptr)))
        ShowConsoleMsg("ReaSolotus: Initialize project \n");
}

void Initialize()
{
    Undo_BeginBlock();

    char mixGuid[64] = "";
    GetProjExtState(nullptr, EXTNAME, "Mix", mixGuid, sizeof(mixGuid));
    MediaTrack* mixbus = GetMixbus(nullptr);
    MediaTrack* solobus = GetSolobus(nullptr);
    bool isMixNew = !mixbus;
    bool isMixReplaced = isMixNew && mixGuid[0]; // the user deleted the one from an earlier Init
    if (!mixbus)
        mixbus = CreateBus("Mix", false);
    if (!solobus)
        solobus = CreateBus("Solo", true);

    Organize(mixbus, solobus, isMixNew, isMixReplaced);
    SanitizeSoloBusChannels(mixbus, solobus);
    SanitizeAllSendsToBuses(mixbus, solobus);
    UpdateProject(EnumProjects(-1, nullptr, 0));

    Undo_EndBlock("ReaSolotus Init", -1);

    ShowConsoleMsg("ReaSolotus: Remember to set output for Mix bus. Master is the solo/control room/phones output.\n");
}

static bool
CommandHook(KbdSectionInfo* sec, const int command, const int val, const int valhw, const int relmode, HWND hwnd)
{
    (void)sec;
    (void)val;
    (void)valhw;
    (void)relmode;
    (void)hwnd;

    if (!state || (command != state->initCommandId && command != state->commandId))
        return false;

    if (state->isBusy)
        return true;

    state->isBusy = true;
    if (command == state->initCommandId)
        Initialize();
    else
        Toggle();
    if (state->hasDamagedList)
        ShowConsoleMsg("ReaSolotus: The list of muted sends was damaged. Check the sends of muted tracks.\n");
    state->hasDamagedList = false;
    state->isBusy = false;
    return true;
}

int ToggleActionCallback(int command_id)
{
    if (!state)
        return -1;

    if (command_id == state->commandId)
        return state->enabled;

    return -1;
}

custom_action_register_t action_registration{0, "AK5K_REASOLOTUS", "ReaSolotus", nullptr};
custom_action_register_t action_init_registration{0, "AK5K_REASOLOTUS_INIT", "ReaSolotus Init", nullptr};

class ReaSolotus : public IReaperControlSurface
{
public:
    const char* GetTypeString() override
    {
        return "REASOLOTUS";
    }

    const char* GetDescString() override
    {
        return "ReaSolotus";
    }

    const char* GetConfigString() override
    {
        return "";
    }

    // Also comes with every change of the active project.
    void SetTrackListChange() override
    {
        if (state)
            state->listProject = nullptr;
    }

    void SetSurfaceSolo(MediaTrack* trackid, bool solo) override
    {
        if (!state || state->isBusy || trackid != GetMasterTrack(nullptr))
            return;
        // A project that was saved while the plugin was on may still monitor a track that isn't soloed anymore.
        if (!state->enabled && (solo || IsMixMonitored(nullptr)))
            return;

        state->isBusy = true;
        PreventUIRefresh(1);
        UpdateSolo(nullptr);
        PreventUIRefresh(-1);
        state->isBusy = false;
    }

    void SetSurfaceMute(MediaTrack* trackid, bool mute) override
    {
        if (!state || state->isBusy || trackid == GetMasterTrack(nullptr))
            return;
        // Unmuting also restores the sends of a project that was saved while the plugin was on.
        if (!state->enabled && mute)
            return;

        state->isBusy = true;
        PreventUIRefresh(1);
        ReaProject* project = EnumProjects(-1, nullptr, 0);
        if (!mute)
            RestoreSends(project, trackid);
        else if (MediaTrack* solobus = GetSolobus(project))
            MuteSends(project, trackid, solobus);
        PreventUIRefresh(-1);
        state->isBusy = false;
    }
};

void Register()
{
    if (!state)
        state = new ReaSolotusState();

    state->enabled = !strcmp(GetExtState(EXTNAME, "enabled"), "1");
    state->commandId = plugin_register("custom_action", &action_registration);
    state->initCommandId = plugin_register("custom_action", &action_init_registration);

    plugin_register("hookcommand2", (void*)&CommandHook);
    plugin_register("toggleaction", (void*)&ToggleActionCallback);

    state->csurf = new ReaSolotus();
    plugin_register("csurf_inst", state->csurf);
}

void Unregister()
{
    if (!state)
        return;

    plugin_register("-csurf_inst", state->csurf);
    plugin_register("-toggleaction", (void*)&ToggleActionCallback);
    plugin_register("-hookcommand2", (void*)&CommandHook);

    if (state->commandId > 0)
        plugin_register("-custom_action", &action_registration);
    if (state->initCommandId > 0)
        plugin_register("-custom_action", &action_init_registration);

    delete state->csurf;
    state->csurf = nullptr;

    delete state;
    state = nullptr;
}

} // namespace reasolotus
