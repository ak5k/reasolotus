#include "reasolotus.h"

#include <algorithm>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <vector>

#include <WDL/wdltypes.h>

#include <reaper_plugin_functions.h>
#include <realtime_check.h>

#define EXTNAME     "ReaSolotus"
#define SEND_MARKER "P_EXT:ReaSolotus_mutedBy"

// More than in a large project. What is not enough grows.
#define RESERVED_TRACK_COUNT 4096
#define RESERVED_SEND_COUNT  4096
#define RESERVED_LIST_SIZE   (512 * 1024) // for that many sends with their two GUIDs, as a power of 2
#define RESERVED_NAMES_SIZE  (64 * 1024)

namespace reasolotus
{
class ReaSolotus;

// A send that the plugin muted because its source track is muted. The project stores a list of them as
//   {source}:{target},0,;{source}:{target},1,;#
// Version 0.3.0 wrote {source}:{target},{target},;# without the indices, and it ignores them.
//
// Each of these sends also has a marker with the GUID of its source track. The marker stays with the send when the
// track is duplicated, or when other sends are removed. The list is for older versions, and for projects that they
// saved.
struct MutedSend
{
    GUID source;
    GUID target;
    int index;      // among the sends from this source to this target, or -1 for the first muted one
    bool hasMarker; // or had it before the send was removed. False until the plugin has seen the marker.
    bool isMatched; // only for SyncMutedSends()
};

enum
{
    TRACK_MUTED = 8, // as in GetTrackState()
    TRACK_SOLOED = 16,
    GUID_LENGTH = 38,
};

// All that the plugin keeps. Register() makes it, before REAPER can call anything else.
class ReaSolotusState
{
public:
    ReaSolotusState();

    int commandId{-1};
    int initCommandId{-1};
    int enabled{0};
    // REAPER calls the plugin back from inside its API functions. Everything runs on its main thread, so this is enough
    // to ignore those calls.
    bool isBusy{false};
    std::vector<MutedSend> mutedSends; // of listProject
    ReaProject* listProject{};
    bool isListStale{true}; // the project may have another text than listText
    bool isListDamaged{false};
    std::string listText;
    std::string loadedText;
    std::vector<int> ownSends;               // the sends of one track that the plugin muted
    std::vector<MediaTrack*> selectedTracks; // these three only for Initialize()
    std::string unroutedTracks;
    std::string failedTracks;
    ReaProject* busProject{};
    MediaTrack* mixbus{}; // of busProject, or null
    MediaTrack* solobus{};
    bool areBusesStale{true}; // the tracks may have changed since then
    ReaSolotus* csurf{};
};

// What REAPER calls must not use the heap.
ReaSolotusState::ReaSolotusState()
{
    mutedSends.reserve(RESERVED_SEND_COUNT);
    listText.reserve(RESERVED_LIST_SIZE);
    loadedText.reserve(RESERVED_LIST_SIZE);
    ownSends.reserve(RESERVED_SEND_COUNT);
    selectedTracks.reserve(RESERVED_TRACK_COUNT);
    unroutedTracks.reserve(RESERVED_NAMES_SIZE);
    failedTracks.reserve(RESERVED_NAMES_SIZE);
}

static std::unique_ptr<ReaSolotusState> state;

// REAPER doesn't save this, so it is needed after every start. Solo in place would mute the other tracks in Mix, too.
static void SetSoloModeToIgnoreRouting()
{
    int size = 0;
    int* soloInPlace = (int*)get_config_var("soloip", &size);
    if (soloInPlace && size == sizeof(int))
    {
        *soloInPlace = 0;
    }
    else
    {
        ShowConsoleMsg(
            "ReaSolotus: Could not set the default solo mode. Set it to ignore routing in REAPER's preferences.\n"
        );
    }
}

// REAPER returns the track as a number.
static MediaTrack* GetTrackOfSend(MediaTrack* track, int category, int index, const char* name)
{
    uintptr_t address = (uintptr_t)GetTrackSendInfo_Value(track, category, index, name);
    return (MediaTrack*)address; // NOLINT(performance-no-int-to-ptr): REAPER dictates it
}

static MediaTrack* GetSendTarget(MediaTrack* track, int sendIndex)
{
    return GetTrackOfSend(track, 0, sendIndex, "P_DESTTRACK");
}

static MediaTrack* GetReceiveSource(MediaTrack* track, int receiveIndex)
{
    return GetTrackOfSend(track, -1, receiveIndex, "P_SRCTRACK");
}

bool HasSend(MediaTrack* src, MediaTrack* dst)
{
    bool res = false;
    for (int i = 0; i < GetTrackNumSends(src, 0); i++)
    {
        auto* p = GetSendTarget(src, i);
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
    {
        return nullptr;
    }

    GUID storedGuid = {};
    stringToGuid(storedText, &storedGuid);
    int trackCount = CountTracks(project);
    for (int i = 0; i < trackCount; i++)
    {
        MediaTrack* track = GetTrack(project, i);
        if (IsSameGuid(GetTrackGUID(track), &storedGuid))
        {
            return track;
        }
    }

    return nullptr;
}

// Finds the buses of a project, unless they are the ones in memory. Every muted track needs them when
// REAPER repeats the states of all tracks.
static void LoadBuses(ReaProject* project)
{
    if (!project)
    {
        project = EnumProjects(-1, nullptr, 0);
    }
    if (state->busProject == project && !state->areBusesStale)
    {
        return;
    }
    state->busProject = project;
    state->mixbus = FindTrackByStoredGuid(project, "Mix");
    state->solobus = FindTrackByStoredGuid(project, "Solo");
    state->areBusesStale = false;
}

MediaTrack* GetMixbus(ReaProject* project)
{
    LoadBuses(project);
    return state->mixbus;
}

MediaTrack* GetSolobus(ReaProject* project)
{
    LoadBuses(project);
    return state->solobus;
}

// Adds the bus above the other tracks of the active project.
static MediaTrack* CreateBus(const char* name, bool sendsToMaster)
{
    InsertTrackAtIndex(GetNumTracks(), false);
    MediaTrack* bus = GetTrack(nullptr, GetNumTracks() - 1);
    GetSetMediaTrackInfo_String(bus, "P_NAME", (char*)name, true);
    // These would otherwise follow the user's preferences for new tracks.
    SetMediaTrackInfo_Value(bus, "B_MAINSEND", sendsToMaster);
    SetMediaTrackInfo_Value(bus, "D_VOL", 1);
    SetMediaTrackInfo_Value(bus, "B_SOLO_DEFEAT", 1);

    SetOnlyTrackSelected(bus);
    ReorderSelectedTracks(0, 0);
    SetTrackSelected(bus, false);

    char guidText[64] = "";
    guidToString(GetTrackGUID(bus), guidText);
    SetProjExtState(nullptr, EXTNAME, name, guidText);
    state->areBusesStale = true;
    return bus;
}

static void SetSendValue(MediaTrack* track, int sendIndex, const char* name, double value)
{
    if (GetTrackSendInfo_Value(track, 0, sendIndex, name) != value)
    {
        SetTrackSendInfo_Value(track, 0, sendIndex, name, value);
    }
}

// The value of I_SRCCHAN for the first channels of a track. The count is 1 or even.
static int GetSourceChannels(int count)
{
    if (count == 1)
    {
        return 1 << 10;
    }
    return count == 2 ? 0 : (count / 2) << 10;
}

// REAPER sends silence when either track has fewer channels than the send.
void SanitizeSendToBus(MediaTrack* sendTrack, MediaTrack* receiveBus)
{
    int trackChannels = (int)GetMediaTrackInfo_Value(sendTrack, "I_NCHAN");
    int busChannels = (int)GetMediaTrackInfo_Value(receiveBus, "I_NCHAN");
    int sourceChannels = GetSourceChannels(std::min(trackChannels, busChannels));

    int sendCount = GetTrackNumSends(sendTrack, 0);
    for (int i = 0; i < sendCount; i++)
    {
        if (GetSendTarget(sendTrack, i) != receiveBus)
        {
            continue;
        }
        SetSendValue(sendTrack, i, "I_SRCCHAN", sourceChannels);
        SetSendValue(sendTrack, i, "I_DSTCHAN", 0);
    }
}

void SanitizeAllSendsToBuses(MediaTrack* mixbus, MediaTrack* solobus)
{
    if (mixbus == nullptr || solobus == nullptr)
    {
        return;
    }

    for (int i = 0; i < GetNumTracks(); i++)
    {
        MediaTrack* tr = GetTrack(0, i);
        if (tr == nullptr)
        {
            continue;
        }

        SanitizeSendToBus(tr, mixbus);
        SanitizeSendToBus(tr, solobus);
    }
}

void SanitizeSoloBusChannels(MediaTrack* mixbus, MediaTrack* solobus)
{
    if (mixbus == nullptr || solobus == nullptr)
    {
        return;
    }

    int mixbusChannels = (int)GetMediaTrackInfo_Value(mixbus, "I_NCHAN");
    int solobusChannels = (int)GetMediaTrackInfo_Value(solobus, "I_NCHAN");

    if (mixbusChannels > 0 && solobusChannels != mixbusChannels)
    {
        SetMediaTrackInfo_Value(solobus, "I_NCHAN", mixbusChannels);
    }
}

// The channels of a send that does what the parent send of a track does.
struct SendChannels
{
    int source; // as I_SRCCHAN
    int target; // as I_DSTCHAN
};

static SendChannels GetParentSendChannels(MediaTrack* track, MediaTrack* parent)
{
    int trackChannels = (int)GetMediaTrackInfo_Value(track, "I_NCHAN");
    int offset = (int)GetMediaTrackInfo_Value(track, "C_MAINSEND_OFFS");
    int count = (int)GetMediaTrackInfo_Value(track, "C_MAINSEND_NCH"); // 0 for all
    int available = std::min(trackChannels, (int)GetMediaTrackInfo_Value(parent, "I_NCHAN") - offset);
    count = count == 0 ? available : std::min(count, available);
    if (count > 1 && count % 2 != 0) // which a send can't have
    {
        count += count < available ? 1 : -1;
    }
    if (count <= 1)
    {
        return {GetSourceChannels(1), offset | 1024};
    }
    return {GetSourceChannels(count), offset};
}

// Doesn't use the user's preferences for new sends, so that the levels stay the same.
static int CreateManagedSend(MediaTrack* sendTrack, MediaTrack* receiveTrack, int mode, SendChannels channels)
{
    int sendIndex = CreateTrackSend(sendTrack, receiveTrack);
    if (sendIndex < 0)
    {
        return sendIndex;
    }
    SetSendValue(sendTrack, sendIndex, "D_VOL", 1);
    SetSendValue(sendTrack, sendIndex, "I_SENDMODE", mode);
    SetSendValue(sendTrack, sendIndex, "I_MIDIFLAGS", 0);
    SetSendValue(sendTrack, sendIndex, "I_SRCCHAN", channels.source);
    SetSendValue(sendTrack, sendIndex, "I_DSTCHAN", channels.target);
    return sendIndex;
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
    {
        return;
    }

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
        MediaTrack* source = GetReceiveSource(solobus, i);
        bool isMonitored = (GetTrackFlags(source) & TRACK_SOLOED) != 0 || (source == mixbus && !isAnySoloed);
        if (isMonitored)
        {
            SanitizeSendToBus(source, solobus);
        }
        bool isMuted = GetTrackSendInfo_Value(solobus, -1, i, "B_MUTE") != 0;
        if (isMuted == isMonitored)
        {
            SetTrackSendInfo_Value(solobus, -1, i, "B_MUTE", !isMonitored);
        }
    }
}

static bool IsMixMonitored(ReaProject* project)
{
    MediaTrack* mixbus = GetMixbus(project);
    MediaTrack* solobus = GetSolobus(project);
    int receiveCount = solobus ? GetTrackNumSends(solobus, -1) : 0;
    for (int i = 0; i < receiveCount; i++)
    {
        if (GetReceiveSource(solobus, i) == mixbus && GetTrackSendInfo_Value(solobus, -1, i, "B_MUTE") == 0)
        {
            return true;
        }
    }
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
        {
            snprintf(index, sizeof(index), "%d,", send->index);
        }
        text.append(source).append(":").append(target).append(",").append(index).append(";");
    }
    text += '#';
    SetProjExtState(project, EXTNAME, "mutedSends", text.c_str());
}

// Reads the list of a project, unless it is the one in memory.
static void LoadMutedSends(ReaProject* project)
{
    if (state->listProject == project && !state->isListStale)
    {
        return;
    }

    std::string& text = state->loadedText;
    int size = BUFSIZ;
    do
    {
        size *= 2;
        text.assign(size, '\0');
        GetProjExtState(project, EXTNAME, "mutedSends", &text[0], size);
    } while ((int)strlen(text.c_str()) + 1 >= size);
    text.resize(strlen(text.c_str()));

    state->isListStale = false;
    if (state->listProject == project && state->listText == text)
    {
        return;
    }
    state->listProject = project;
    state->listText = text;
    state->mutedSends.clear();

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
        {
            state->mutedSends.push_back({source, guid, -1, false, false});
        }
        else if (position[0] >= '0' && position[0] <= '9' && !state->mutedSends.empty())
        {
            state->mutedSends.back().index = (int)strtol(position, nullptr, 10);
        }

        if (separator == ';')
        {
            hasSource = false;
        }
        position += length;
        if (separator && separator != '#')
        {
            position++;
        }
    }

    // The list ends with "#". Without it, the part that is readable stays.
    state->isListDamaged = !text.empty() && *position != '#';
    if (state->isListDamaged)
    {
        StoreMutedSends(project);
        ShowConsoleMsg("ReaSolotus: The list of muted sends was damaged. Check the sends of muted tracks.\n");
    }
}

static MutedSend GetMutedSend(MediaTrack* track, int sendIndex)
{
    MediaTrack* target = GetSendTarget(track, sendIndex);
    MutedSend send = {*GetTrackGUID(track), *GetTrackGUID(target), 0, false, false};
    for (int i = 0; i < sendIndex; i++)
    {
        if (GetSendTarget(track, i) == target)
        {
            send.index++;
        }
    }
    return send;
}

static bool GetSendMarker(MediaTrack* track, int sendIndex, GUID* source)
{
    char text[4096] = "";
    if (!GetSetTrackSendInfo_String || !GetSetTrackSendInfo_String(track, 0, sendIndex, SEND_MARKER, text, false))
    {
        return false;
    }
    stringToGuid(text, source);
    return text[0] != 0;
}

// Null removes it. Returns false when REAPER can't store it.
static bool SetSendMarker(MediaTrack* track, int sendIndex, const GUID* source)
{
    char text[64] = "";
    if (source)
    {
        guidToString(source, text);
    }
    return GetSetTrackSendInfo_String && GetSetTrackSendInfo_String(track, 0, sendIndex, SEND_MARKER, text, true);
}

// Whether a muted send is muted because of its track, so that unmuting the track also unmutes the send. Otherwise the
// user muted it.
static bool IsMutedByPlugin(MediaTrack* track, int sendIndex)
{
    MutedSend send = GetMutedSend(track, sendIndex);
    bool isTrackInList = false;
    bool isTargetInList = false;
    bool isSendInList = false;
    int unknownIndexCount = 0;
    for (const MutedSend& other : state->mutedSends)
    {
        if (!IsSameGuid(&other.source, &send.source))
        {
            continue;
        }
        isTrackInList = true;
        if (!IsSameGuid(&other.target, &send.target))
        {
            continue;
        }
        isTargetInList = true;
        if (other.hasMarker) // it stands for a send with a marker
        {
            continue;
        }
        if (other.index < 0)
        {
            unknownIndexCount++;
        }
        else if (other.index == send.index)
        {
            isSendInList = true;
        }
    }

    GUID marker = {};
    if (GetSendMarker(track, sendIndex, &marker))
    {
        if (!IsSameGuid(&marker, &send.source)) // a copy of another track
        {
            return true;
        }
        if (isTargetInList || state->isListDamaged)
        {
            return true;
        }
        // An older version leaves the marker when it unmutes the send. A muted track without any entries comes from
        // another project, or from undo.
        int flags = 0;
        GetTrackState(track, &flags);
        return !isTrackInList && (flags & TRACK_MUTED);
    }

    if (!isSendInList && unknownIndexCount == 0)
    {
        return false;
    }
    int mutedIndex = 0;
    int count = GetTrackNumSends(track, 0);
    for (int i = 0; i < count; i++)
    {
        MutedSend other = GetMutedSend(track, i);
        if (!IsSameGuid(&other.target, &send.target))
        {
            continue;
        }
        if (GetSendMarker(track, i, &marker)) // an entry without an own marker is for this one
        {
            return false;
        }
        if (i < sendIndex && GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0)
        {
            mutedIndex++;
        }
    }
    return isSendInList || mutedIndex < unknownIndexCount;
}

static MutedSend* FindUnmatchedEntry(const MutedSend* send, int index)
{
    for (MutedSend& entry : state->mutedSends)
    {
        if (!entry.isMatched
            && entry.index == index
            && IsSameGuid(&entry.source, &send->source)
            && IsSameGuid(&entry.target, &send->target))
        {
            return &entry;
        }
    }
    return nullptr;
}

// Updates the list and the markers for a muted track. With a Solo bus it also mutes the sends to all other tracks.
// Changes the project only when something is different. Returns true when the list has to be stored.
static bool SyncMutedSends(ReaProject* project, MediaTrack* track, MediaTrack* solobus)
{
    LoadMutedSends(project);
    GUID trackGuid = *GetTrackGUID(track);

    // First without changes, since the sends to the same target depend on each other.
    state->ownSends.clear();
    int count = GetTrackNumSends(track, 0);
    for (int i = 0; i < count; i++)
    {
        if (solobus && GetSendTarget(track, i) == solobus)
        {
            continue;
        }
        bool isMuted = GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0;
        if (isMuted ? IsMutedByPlugin(track, i) : solobus != nullptr)
        {
            state->ownSends.push_back(i);
        }
    }

    bool isChanged = false;
    for (MutedSend& entry : state->mutedSends)
    {
        entry.isMatched = false;
    }
    int ownCount = (int)state->ownSends.size();
    for (int i = 0, own = 0; i < count; i++)
    {
        GUID marker = {};
        bool hasMarker = GetSendMarker(track, i, &marker);
        if (own == ownCount || state->ownSends[own] != i)
        {
            if (hasMarker)
            {
                SetSendMarker(track, i, nullptr); // the user has unmuted the send since then
            }
            continue;
        }
        own++;

        bool isMuted = GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0;
        if (!isMuted)
        {
            SetTrackSendInfo_Value(track, 0, i, "B_MUTE", 1);
        }
        // A send that an older version muted gets no marker, so that opening its project changes nothing.
        if (hasMarker ? !IsSameGuid(&marker, &trackGuid) : !isMuted)
        {
            hasMarker = SetSendMarker(track, i, &trackGuid);
        }

        MutedSend send = GetMutedSend(track, i);
        MutedSend* entry = FindUnmatchedEntry(&send, send.index);
        if (!entry)
        {
            entry = FindUnmatchedEntry(&send, -1);
        }
        if (!entry)
        {
            state->mutedSends.push_back(send);
            entry = &state->mutedSends.back();
            isChanged = true;
        }
        entry->isMatched = true;
        entry->hasMarker = hasMarker;
    }

    // Entries that had a marker are for sends that are gone, or that the user has unmuted. The marker also decides when
    // another send to the same target has one.
    for (int i = (int)state->mutedSends.size() - 1; i >= 0; i--)
    {
        const MutedSend* entry = &state->mutedSends[i];
        if (entry->isMatched || !IsSameGuid(&entry->source, &trackGuid))
        {
            continue;
        }
        bool isObsolete = entry->hasMarker;
        for (const MutedSend& other : state->mutedSends)
        {
            if (other.isMatched && other.hasMarker && IsSameGuid(&other.target, &entry->target))
            {
                isObsolete = true;
            }
        }
        if (!isObsolete)
        {
            continue;
        }
        state->mutedSends.erase(state->mutedSends.begin() + i);
        isChanged = true;
    }
    return isChanged;
}

// Unmutes the sends that SyncMutedSends() muted. Returns true when the list has to be stored.
static bool RestoreSends(ReaProject* project, MediaTrack* track)
{
    LoadMutedSends(project);
    state->ownSends.clear();
    int count = GetTrackNumSends(track, 0);
    for (int i = 0; i < count; i++)
    {
        if (GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0 && IsMutedByPlugin(track, i))
        {
            state->ownSends.push_back(i);
        }
    }
    for (int i : state->ownSends)
    {
        SetTrackSendInfo_Value(track, 0, i, "B_MUTE", 0);
    }

    GUID marker = {};
    for (int i = 0; i < count; i++)
    {
        if (GetSendMarker(track, i, &marker))
        {
            SetSendMarker(track, i, nullptr);
        }
    }

    bool isChanged = false;
    GUID trackGuid = *GetTrackGUID(track);
    for (int i = (int)state->mutedSends.size() - 1; i >= 0; i--)
    {
        if (!IsSameGuid(&state->mutedSends[i].source, &trackGuid))
        {
            continue;
        }
        state->mutedSends.erase(state->mutedSends.begin() + i);
        isChanged = true;
    }
    return isChanged;
}

// Brings the sends in line with the muted and soloed tracks.
static void UpdateProject(ReaProject* project)
{
    state->isListStale = true;
    state->areBusesStale = true;
    MediaTrack* solobus = GetSolobus(project);
    PreventUIRefresh(1);
    bool isChanged = false;
    int trackCount = CountTracks(project);
    for (int i = 0; i < trackCount; i++)
    {
        MediaTrack* track = GetTrack(project, i);
        bool isTrackMuted = (GetTrackFlags(track) & TRACK_MUTED) != 0;
        if (isTrackMuted ? SyncMutedSends(project, track, solobus) : RestoreSends(project, track))
        {
            isChanged = true;
        }
    }
    if (isChanged)
    {
        StoreMutedSends(project);
    }
    UpdateSolo(project);
    PreventUIRefresh(-1);
}

// Whether a track has a send that plays its main signal on these channels of the target. Without channels any will do,
// since Init resets those of the sends to Mix.
static bool HasMainSend(MediaTrack* track, MediaTrack* target, const SendChannels* channels)
{
    LoadMutedSends(EnumProjects(-1, nullptr, 0));
    int sendCount = GetTrackNumSends(track, 0);
    for (int i = 0; i < sendCount; i++)
    {
        if (GetSendTarget(track, i) != target)
        {
            continue;
        }
        if (GetTrackSendInfo_Value(track, 0, i, "D_VOL") <= 0)
        {
            continue;
        }
        if (GetTrackSendInfo_Value(track, 0, i, "B_MUTE") != 0 && !IsMutedByPlugin(track, i))
        {
            continue;
        }
        if (!channels)
        {
            return true;
        }
        // Others can be sidechains, or only send MIDI (-1). The tracks may have got more channels since an earlier
        // Init.
        int source = (int)GetTrackSendInfo_Value(track, 0, i, "I_SRCCHAN");
        bool isFromFirstChannel = source >= 0 && (source & 1023) == 0;
        bool isSameWidth = (source >> 10 == 1) == (channels->source >> 10 == 1);
        if (isFromFirstChannel && isSameWidth && GetTrackSendInfo_Value(track, 0, i, "I_DSTCHAN") == channels->target)
        {
            return true;
        }
    }
    return false;
}

static bool HasOutputBesidesSolo(MediaTrack* track, MediaTrack* solobus)
{
    if (GetMediaTrackInfo_Value(track, "B_MAINSEND") > 0 || GetTrackNumSends(track, 1) > 0)
    {
        return true;
    }
    int sendCount = GetTrackNumSends(track, 0);
    for (int i = 0; i < sendCount; i++)
    {
        if (GetSendTarget(track, i) != solobus)
        {
            return true;
        }
    }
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
    bool keepsFolders = false;
    std::string& unroutedTracks = state->unroutedTracks;
    std::string& failedTracks = state->failedTracks;
    unroutedTracks.clear();
    failedTracks.clear();

    for (int i = 0; i < trackCount; i++)
    {
        MediaTrack* tr = GetTrack(0, i);

        if (GetTrackNumSends(tr, 1) > 0)
        {
            SetMediaTrackInfo_Value(tr, "B_SOLO_DEFEAT", 1);
        }

        bool hasSoloSend = true;
        if (!HasSend(tr, solobus) && tr != solobus)
        {
            // Init sets the channels of all sends to the buses at the end.
            int j = CreateManagedSend(tr, solobus, 3, {0, 0});
            hasSoloSend = j >= 0;
            if (hasSoloSend)
            {
                SetSendValue(tr, j, "B_MUTE", (tr == mixbus) ? 0 : 1);
            }
            else
            {
                AppendTrack(&failedTracks, i);
            }
        }

        MediaTrack* parent = GetParentTrack(tr);
        if (parent != nullptr)
        {
            folderFound = true;
        }

        if (tr != mixbus && tr != solobus)
        {
            MediaTrack* target = parent != nullptr && parent != solobus ? parent : mixbus;
            SendChannels channels = {0, 0};
            if (target != mixbus)
            {
                channels = GetParentSendChannels(tr, target);
            }

            // A track that sends to Mix from an earlier Init has no parent send anymore.
            bool hasOutput = GetMediaTrackInfo_Value(tr, "B_MAINSEND") > 0 || HasMainSend(tr, mixbus, nullptr);
            // The sends to the old Mix are gone together with it.
            if (isMixReplaced && !HasOutputBesidesSolo(tr, solobus))
            {
                hasOutput = true;
            }
            if (isMixNew && !hasOutput)
            {
                AppendTrack(&unroutedTracks, i);
            }
            if (hasOutput
                && !HasMainSend(tr, target, target == mixbus ? nullptr : &channels)
                && CreateManagedSend(tr, target, 0, channels) < 0)
            {
                if (hasSoloSend) // otherwise it is in the list already
                {
                    AppendTrack(&failedTracks, i);
                }
                keepsFolders = true;
                continue; // with the output that it has
            }

            for (int j = GetTrackNumSends(tr, 0) - 1; j >= 0 && hasOutput && target != mixbus; j--)
            {
                MediaTrack* dst = GetSendTarget(tr, j);
                if (dst == mixbus)
                {
                    RemoveTrackSend(tr, 0, j);
                }
            }
        }

        if (tr != solobus)
        {
            SetMediaTrackInfo_Value(tr, "B_MAINSEND", 0);
        }
    }

    // Only now, since a folder that is closed too early hides the parent of the tracks in it.
    for (int i = 0; i < trackCount && folderFound && !keepsFolders; i++)
    {
        if (GetMediaTrackInfo_Value(GetTrack(0, i), "I_FOLDERDEPTH") != 0)
        {
            SetMediaTrackInfo_Value(GetTrack(0, i), "I_FOLDERDEPTH", 0);
        }
    }

    SetMediaTrackInfo_Value(mixbus, "B_SOLO_DEFEAT", 1);
    SetMediaTrackInfo_Value(solobus, "B_SOLO_DEFEAT", 1);

    if (folderFound)
    {
        ShowConsoleMsg("ReaSolotus: Folders not supported. Use sends instead. \n");
    }
    if (!failedTracks.empty())
    {
        ShowConsoleMsg("ReaSolotus: REAPER added no send for these tracks. They keep their old output:\n");
        ShowConsoleMsg(failedTracks.c_str());
    }
    if (!unroutedTracks.empty())
    {
        ShowConsoleMsg(
            "ReaSolotus: These tracks have no parent send, and get no send to Mix. Add one if you need it:\n"
        );
        ShowConsoleMsg(unroutedTracks.c_str());
    }
}

static void Toggle()
{
    state->enabled = !state->enabled;
    SetExtState(EXTNAME, "enabled", state->enabled ? "1" : "0", true);
    if (state->enabled)
    {
        SetSoloModeToIgnoreRouting();
    }
    for (int i = 0; ReaProject* project = EnumProjects(i, nullptr, 0); i++)
    {
        UpdateProject(project);
    }

    if (state->enabled && (!GetMixbus(nullptr) || !GetSolobus(nullptr)))
    {
        ShowConsoleMsg("ReaSolotus: Initialize project \n");
    }
}

void Initialize()
{
    Undo_BeginBlock();
    PreventUIRefresh(1);

    std::vector<MediaTrack*>& selectedTracks = state->selectedTracks; // CreateBus() changes the selection
    selectedTracks.clear();
    for (int i = 0; i < CountTracks(nullptr); i++)
    {
        if (GetMediaTrackInfo_Value(GetTrack(nullptr, i), "I_SELECTED") > 0)
        {
            selectedTracks.push_back(GetTrack(nullptr, i));
        }
    }
    if (GetMediaTrackInfo_Value(GetMasterTrack(nullptr), "I_SELECTED") > 0)
    {
        selectedTracks.push_back(GetMasterTrack(nullptr));
    }

    char mixGuid[64] = "";
    GetProjExtState(nullptr, EXTNAME, "Mix", mixGuid, sizeof(mixGuid));
    MediaTrack* mixbus = GetMixbus(nullptr);
    MediaTrack* solobus = GetSolobus(nullptr);
    bool isMixNew = !mixbus;
    bool isMixReplaced = isMixNew && mixGuid[0]; // the user deleted the one from an earlier Init
    if (!mixbus)
    {
        mixbus = CreateBus("Mix", false);
    }
    if (!solobus)
    {
        solobus = CreateBus("Solo", true);
    }
    for (MediaTrack* track : selectedTracks)
    {
        SetTrackSelected(track, true);
    }

    Organize(mixbus, solobus, isMixNew, isMixReplaced);
    SanitizeSoloBusChannels(mixbus, solobus);
    SanitizeAllSendsToBuses(mixbus, solobus);
    UpdateProject(EnumProjects(-1, nullptr, 0));
    SetSoloModeToIgnoreRouting();

    PreventUIRefresh(-1);
    Undo_EndBlock("ReaSolotus Init", -1);

    ShowConsoleMsg("ReaSolotus: Remember to set output for Mix bus. Master is the solo/control room/phones output.\n");
    if (!state->enabled)
    {
        ShowConsoleMsg("ReaSolotus: It is off. Run the action \"ReaSolotus\" to turn it on.\n");
    }
}

static bool CommandHook(
    KbdSectionInfo* sec,
    const int command,
    const int val,
    const int valhw,
    const int relmode,
    HWND hwnd
) REALTIME_CHECKED
{
    (void)sec;
    (void)valhw;
    (void)relmode;
    (void)hwnd;

    if (!state || (command != state->initCommandId && command != state->commandId))
    {
        return false;
    }

    // REAPER runs the action again with 0 when a MIDI button is released.
    if (val == 0 || state->isBusy)
    {
        return true;
    }

    state->isBusy = true;
    if (command == state->initCommandId)
    {
        Initialize();
    }
    else
    {
        Toggle();
    }
    state->isBusy = false;
    return true;
}

int ToggleActionCallback(int command) REALTIME_CHECKED
{
    if (!state)
    {
        return -1;
    }

    if (command == state->commandId)
    {
        return state->enabled;
    }

    return -1;
}

custom_action_register_t toggleAction{0, "AK5K_REASOLOTUS", "ReaSolotus", nullptr};
custom_action_register_t initAction{0, "AK5K_REASOLOTUS_INIT", "ReaSolotus Init", nullptr};

class ReaSolotus : public IReaperControlSurface
{
public:
    const char* GetTypeString() REALTIME_CHECKED override
    {
        return "REASOLOTUS";
    }

    const char* GetDescString() REALTIME_CHECKED override
    {
        return "ReaSolotus";
    }

    const char* GetConfigString() REALTIME_CHECKED override
    {
        return "";
    }

    // Also comes with every change of the active project.
    void SetTrackListChange() REALTIME_CHECKED override
    {
        if (!state)
        {
            return;
        }
        state->isListStale = true;
        state->areBusesStale = true;
        // REAPER empties a tab before it opens another project in it, which can have the same list.
        if (CountTracks(nullptr) == 0)
        {
            state->listProject = nullptr;
        }
    }

    void SetSurfaceSolo(MediaTrack* trackid, bool solo) REALTIME_CHECKED override
    {
        if (!state || state->isBusy || trackid != GetMasterTrack(nullptr))
        {
            return;
        }
        // A project that was saved while the plugin was on may still monitor a track that isn't soloed anymore.
        if (!state->enabled && (solo || IsMixMonitored(nullptr)))
        {
            return;
        }

        state->isBusy = true;
        PreventUIRefresh(1);
        UpdateSolo(nullptr);
        PreventUIRefresh(-1);
        state->isBusy = false;
    }

    void SetSurfaceMute(MediaTrack* trackid, bool mute) REALTIME_CHECKED override
    {
        if (!state || state->isBusy || trackid == GetMasterTrack(nullptr))
        {
            return;
        }
        // REAPER also calls this for a duplicated or pasted track before it is in the project.
        if (!GetTrackGUID(trackid))
        {
            return;
        }
        state->isBusy = true;
        PreventUIRefresh(1);
        ReaProject* project = EnumProjects(-1, nullptr, 0);
        // Also while the plugin is off, for a project that was saved while it was on. It mutes nothing then.
        MediaTrack* solobus = state->enabled ? GetSolobus(project) : nullptr;
        if (mute ? SyncMutedSends(project, trackid, solobus) : RestoreSends(project, trackid))
        {
            StoreMutedSends(project);
        }
        PreventUIRefresh(-1);
        state->isBusy = false;
    }
};

static void RemoveActions()
{
    if (state->commandId > 0)
    {
        plugin_register("-custom_action", &toggleAction);
    }
    if (state->initCommandId > 0)
    {
        plugin_register("-custom_action", &initAction);
    }
}

void Register()
{
    if (!state)
    {
        state = std::make_unique<ReaSolotusState>();
    }

    state->commandId = plugin_register("custom_action", &toggleAction);
    state->initCommandId = plugin_register("custom_action", &initAction);
    if (state->commandId <= 0 || state->initCommandId <= 0)
    {
        ShowConsoleMsg("ReaSolotus did not start: another copy of it is already loaded.\n");
        RemoveActions();
        state.reset();
        return;
    }

    state->enabled = !strcmp(GetExtState(EXTNAME, "enabled"), "1");
    if (state->enabled)
    {
        SetSoloModeToIgnoreRouting();
    }

    plugin_register("hookcommand2", (void*)&CommandHook);
    plugin_register("toggleaction", (void*)&ToggleActionCallback);

    state->csurf = new ReaSolotus();
    plugin_register("csurf_inst", state->csurf);
}

void Unregister()
{
    if (!state)
    {
        return;
    }

    plugin_register("-csurf_inst", state->csurf);
    plugin_register("-toggleaction", (void*)&ToggleActionCallback);
    plugin_register("-hookcommand2", (void*)&CommandHook);
    RemoveActions();

    delete state->csurf;
    state.reset();
}

} // namespace reasolotus
