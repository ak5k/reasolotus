#include "fake_reaper.h"

#include <algorithm>
#include <utility>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <gtest/gtest.h>
#include <reaper_plugin_functions.h>

FakeReaper fakeReaper;

// Folder level of each track, 0 at the top
static std::vector<int> GetLevels(const FakeProject* project)
{
    std::vector<int> levels;
    int level = 0;
    for (const std::unique_ptr<FakeTrack>& track : project->tracks)
    {
        levels.push_back(level);
        level = std::max(0, level + track->folderDepth);
    }
    return levels;
}

static int FindTrackIndex(const FakeProject* project, const FakeTrack* track)
{
    for (int i = 0; i < (int)project->tracks.size(); i++)
    {
        if (project->tracks[i].get() == track)
        {
            return i;
        }
    }
    return -1;
}

static FakeProject* FindProjectOfTrack(const FakeTrack* track)
{
    for (const std::unique_ptr<FakeProject>& project : fakeReaper.projects)
    {
        if (track == &project->master || FindTrackIndex(project.get(), track) >= 0)
        {
            return project.get();
        }
    }
    return nullptr;
}

static FakeProject* GetProject(ReaProject* handle)
{
    if (!handle)
    {
        return fakeReaper.activeProject;
    }
    for (const std::unique_ptr<FakeProject>& project : fakeReaper.projects)
    {
        if (project.get() == (FakeProject*)handle)
        {
            return project.get();
        }
    }
    ADD_FAILURE() << "The project is not open.";
    return fakeReaper.activeProject;
}

// REAPER would crash with a track that doesn't exist.
static FakeTrack* GetTrackOrFail(MediaTrack* handle)
{
    FakeTrack* track = (FakeTrack*)handle;
    if (FindProjectOfTrack(track))
    {
        return track;
    }
    ADD_FAILURE() << "The track doesn't exist.";
    return nullptr;
}

static std::vector<IReaperControlSurface*> GetSurfaces()
{
    std::vector<IReaperControlSurface*> surfaces;
    for (const FakeRegistration& registration : fakeReaper.registrations)
    {
        if (registration.type == "csurf_inst")
        {
            surfaces.push_back((IReaperControlSurface*)registration.pointer);
        }
    }
    return surfaces;
}

static void NotifySolo(FakeTrack* track, bool isSoloed)
{
    for (IReaperControlSurface* surface : GetSurfaces())
    {
        surface->SetSurfaceSolo((MediaTrack*)track, isSoloed);
    }
}

static void NotifyTrack(FakeTrack* track)
{
    for (IReaperControlSurface* surface : GetSurfaces())
    {
        surface->SetSurfaceMute((MediaTrack*)track, track->isMuted);
    }
    NotifySolo(track, track->solo != 0);
}

static void NotifyMasterSolo()
{
    bool isAnySoloed = false;
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.activeProject->tracks)
    {
        isAnySoloed = isAnySoloed || track->solo != 0;
    }
    NotifySolo(&fakeReaper.activeProject->master, isAnySoloed);
}

static void NotifyAllTracks()
{
    for (IReaperControlSurface* surface : GetSurfaces())
    {
        surface->SetSurfaceMute((MediaTrack*)&fakeReaper.activeProject->master, false);
    }
    for (int i = 0; i < (int)fakeReaper.activeProject->tracks.size(); i++)
    {
        NotifyTrack(fakeReaper.activeProject->tracks[i].get());
    }
    NotifyMasterSolo();
}

static void NotifyTrackListChange()
{
    fakeReaper.notificationDepth++;
    for (IReaperControlSurface* surface : GetSurfaces())
    {
        surface->SetTrackListChange();
    }
    NotifyAllTracks();
    fakeReaper.notificationDepth--;
}

static double ToValue(const void* pointer)
{
    return (double)(uintptr_t)pointer;
}

static ReaProject* FakeEnumProjects(int index, char*, int)
{
    if (index == -1)
    {
        return (ReaProject*)fakeReaper.activeProject;
    }
    return index >= 0 && index < (int)fakeReaper.projects.size() ? (ReaProject*)fakeReaper.projects[index].get()
                                                                 : nullptr;
}

static MediaTrack* FakeGetMasterTrack(ReaProject* project)
{
    return (MediaTrack*)&GetProject(project)->master;
}

static int FakeGetNumTracks()
{
    return (int)fakeReaper.activeProject->tracks.size();
}

static int FakeCountTracks(ReaProject* project)
{
    return (int)GetProject(project)->tracks.size();
}

static MediaTrack* FakeGetTrack(ReaProject* handle, int index)
{
    FakeProject* project = GetProject(handle);
    if (index < 0 || index >= (int)project->tracks.size())
    {
        return nullptr;
    }
    return (MediaTrack*)project->tracks[index].get();
}

static MediaTrack* FakeGetParentTrack(MediaTrack* handle)
{
    FakeTrack* track = GetTrackOrFail(handle);
    return track ? (MediaTrack*)GetFakeParent(track) : nullptr;
}

static GUID* FakeGetTrackGUID(MediaTrack* handle)
{
    static GUID none = {};
    if ((FakeTrack*)handle == fakeReaper.incomingTrack)
    {
        return nullptr;
    }
    FakeTrack* track = GetTrackOrFail(handle);
    return track ? &track->guid : &none;
}

static void FakeguidToString(const GUID* guid, char* text)
{
    const unsigned char* data = guid->Data4;
    snprintf(
        text,
        64,
        "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        (unsigned int)guid->Data1,
        (unsigned int)guid->Data2,
        (unsigned int)guid->Data3,
        data[0],
        data[1],
        data[2],
        data[3],
        data[4],
        data[5],
        data[6],
        data[7]
    );
}

static void FakestringToGuid(const char* text, GUID* guid)
{
    unsigned int values[11] = {};
    *guid = {};
    // At most 8 digits are read, so none can overflow.
    // NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion)
    if (sscanf(
            text,
            "{%8X-%4X-%4X-%2X%2X-%2X%2X%2X%2X%2X%2X}",
            &values[0],
            &values[1],
            &values[2],
            &values[3],
            &values[4],
            &values[5],
            &values[6],
            &values[7],
            &values[8],
            &values[9],
            &values[10]
        )
        != 11)
    {
        return;
    }
    guid->Data1 = values[0];
    guid->Data2 = values[1];
    guid->Data3 = values[2];
    for (int i = 0; i < 8; i++)
    {
        guid->Data4[i] = values[i + 3];
    }
}

static const char* FakeGetTrackState(MediaTrack* handle, int* flags)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (!track)
    {
        return nullptr;
    }
    *flags = 0;
    if (track->folderDepth > 0)
    {
        *flags |= 1;
    }
    if (track->isSelected)
    {
        *flags |= 2;
    }
    if (track->isMuted)
    {
        *flags |= 8;
    }
    if (track->solo != 0)
    {
        *flags |= 16;
    }
    if (track->solo == 2 || track->solo == 6)
    {
        *flags |= 32;
    }
    return track->name.c_str();
}

static double FakeGetMediaTrackInfo_Value(MediaTrack* handle, const char* name)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (!track)
    {
        return 0.;
    }
    FakeProject* project = FindProjectOfTrack(track);
    if (!strcmp(name, "IP_TRACKNUMBER"))
    {
        return track == &project->master ? -1 : FindTrackIndex(project, track) + 1;
    }
    if (!strcmp(name, "P_PARTRACK"))
    {
        return ToValue(GetFakeParent(track));
    }
    if (!strcmp(name, "P_PROJECT"))
    {
        return ToValue(project);
    }
    if (!strcmp(name, "I_NCHAN"))
    {
        return track->channelCount;
    }
    if (!strcmp(name, "I_FOLDERDEPTH"))
    {
        return track->folderDepth;
    }
    if (!strcmp(name, "I_SELECTED"))
    {
        return track->isSelected;
    }
    if (!strcmp(name, "I_SOLO"))
    {
        return track->solo;
    }
    if (!strcmp(name, "B_MUTE"))
    {
        return track->isMuted;
    }
    if (!strcmp(name, "B_MAINSEND"))
    {
        return track->sendsToParent;
    }
    if (!strcmp(name, "C_MAINSEND_OFFS"))
    {
        return track->parentSendOffset;
    }
    if (!strcmp(name, "C_MAINSEND_NCH"))
    {
        return track->parentSendCount;
    }
    if (!strcmp(name, "B_SOLO_DEFEAT"))
    {
        return track->isSoloDefeated;
    }
    ADD_FAILURE() << "The fake doesn't model the track value " << name;
    return 0.;
}

static bool FakeSetMediaTrackInfo_Value(MediaTrack* handle, const char* name, double value)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (!track)
    {
        return false;
    }
    if (!strcmp(name, "I_NCHAN"))
    {
        int count = (int)value;
        if (count < 2 || count > 128 || count % 2 != 0)
        {
            ADD_FAILURE() << "A track can't have " << count << " channels.";
            return false;
        }
        track->channelCount = count;
    }
    else if (!strcmp(name, "D_VOL"))
    {
        track->volume = value;
    }
    else if (!strcmp(name, "I_FOLDERDEPTH"))
    {
        track->folderDepth = (int)value;
        NotifyTrackListChange();
    }
    else if (!strcmp(name, "B_MAINSEND"))
    {
        track->sendsToParent = value != 0.;
        NotifyTrack(track);
    }
    else if (!strcmp(name, "B_SOLO_DEFEAT"))
    {
        track->isSoloDefeated = value != 0.;
        NotifyTrack(track);
    }
    else
    {
        ADD_FAILURE() << "The fake can't set the track value " << name;
        return false;
    }
    return true;
}

static bool FakeGetSetMediaTrackInfo_String(MediaTrack* handle, const char* name, char* text, bool isSet)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (!track)
    {
        return false;
    }
    if (strcmp(name, "P_NAME") != 0 || !isSet)
    {
        ADD_FAILURE() << "The fake can only set the name of a track, not get or set " << name;
        return false;
    }
    track->name = text;
    return true;
}

static FakeTrack* InsertTrack(FakeProject* project, int index, const char* name)
{
    std::unique_ptr<FakeTrack> track(new FakeTrack());
    track->guid.Data1 = fakeReaper.nextGuid++;
    track->guid.Data4[0] = 0xAB;
    track->name = name;
    FakeTrack* inserted = track.get();
    project->tracks.insert(project->tracks.begin() + index, std::move(track));
    return inserted;
}

static void FakeInsertTrackAtIndex(int index, bool)
{
    FakeProject* project = fakeReaper.activeProject;
    FakeTrack* track = InsertTrack(project, std::clamp(index, 0, (int)project->tracks.size()), "");
    track->sendsToParent = fakeReaper.newTrackSendsToParent;
    track->volume = fakeReaper.newTrackVolume;
    NotifyTrackListChange();
}

static void FakeSetTrackSelected(MediaTrack* handle, bool isSelected)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (track)
    {
        track->isSelected = isSelected;
    }
}

static void FakeSetOnlyTrackSelected(MediaTrack* handle)
{
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.activeProject->tracks)
    {
        track->isSelected = false;
    }
    fakeReaper.activeProject->master.isSelected = false;
    FakeSetTrackSelected(handle, true);
}

static bool FakeReorderSelectedTracks(int beforeIndex, int makePreviousFolder)
{
    FakeProject* project = fakeReaper.activeProject;
    int count = (int)project->tracks.size();
    if (makePreviousFolder != 0 || beforeIndex < 0 || beforeIndex > count)
    {
        ADD_FAILURE() << "The fake can't move tracks to " << beforeIndex << " with mode " << makePreviousFolder;
        return false;
    }

    std::vector<int> levels = GetLevels(project);
    std::vector<int> moved; // the selected tracks with their children
    std::vector<int> movedLevels;
    for (int i = 0; i < count; i++)
    {
        if (!project->tracks[i]->isSelected)
        {
            continue;
        }
        int root = i;
        moved.push_back(i);
        movedLevels.push_back(0);
        while (i + 1 < count && levels[i + 1] > levels[root])
        {
            i++;
            moved.push_back(i);
            movedLevels.push_back(levels[i] - levels[root]);
        }
    }
    if (moved.empty())
    {
        return false;
    }

    while (beforeIndex < count && std::find(moved.begin(), moved.end(), beforeIndex) != moved.end())
    {
        beforeIndex++;
    }
    int targetLevel = beforeIndex < count ? levels[beforeIndex] : 0;

    std::vector<int> order;
    std::vector<int> newLevels;
    for (int i = 0; i <= count; i++)
    {
        if (i == beforeIndex)
        {
            for (int j = 0; j < (int)moved.size(); j++)
            {
                order.push_back(moved[j]);
                newLevels.push_back(targetLevel + movedLevels[j]);
            }
        }
        if (i < count && std::find(moved.begin(), moved.end(), i) == moved.end())
        {
            order.push_back(i);
            newLevels.push_back(levels[i]);
        }
    }

    std::vector<std::unique_ptr<FakeTrack>> tracks;
    for (int i = 0; i < count; i++)
    {
        int nextLevel = i + 1 < count ? newLevels[i + 1] : 0;
        tracks.push_back(std::move(project->tracks[order[i]]));
        tracks.back()->folderDepth = nextLevel - newLevels[i];
    }
    project->tracks = std::move(tracks);
    NotifyTrackListChange();
    return true;
}

// Positions in FakeProject::sends of the sends (category 0) or receives (below 0) of a track, in REAPER's order
static std::vector<int> FindSends(const FakeProject* project, const FakeTrack* track, int category)
{
    std::vector<int> found;
    for (int i = 0; i < (int)project->sends.size(); i++)
    {
        if (track == (category < 0 ? project->sends[i].target : project->sends[i].source))
        {
            found.push_back(i);
        }
    }
    if (category >= 0)
    {
        std::stable_sort(
            found.begin(),
            found.end(),
            [project](int a, int b)
            {
                return FindTrackIndex(project, project->sends[a].target)
                     < FindTrackIndex(project, project->sends[b].target);
            }
        );
    }
    return found;
}

static FakeSend* GetSendOrFail(MediaTrack* handle, int category, int index)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (!track)
    {
        return nullptr;
    }
    FakeProject* project = FindProjectOfTrack(track);
    std::vector<int> sends = FindSends(project, track, category);
    if (category > 0 || index < 0 || index >= (int)sends.size())
    {
        ADD_FAILURE() << track->name << " has no send " << index << " of category " << category;
        return nullptr;
    }
    return &project->sends[sends[index]];
}

static int FakeGetTrackNumSends(MediaTrack* handle, int category)
{
    FakeTrack* track = GetTrackOrFail(handle);
    if (!track)
    {
        return 0;
    }
    if (category > 0)
    {
        return track->hardwareOutputCount;
    }
    return (int)FindSends(FindProjectOfTrack(track), track, category).size();
}

static int FakeCreateTrackSend(MediaTrack* sourceHandle, MediaTrack* targetHandle)
{
    FakeTrack* source = GetTrackOrFail(sourceHandle);
    FakeTrack* target = GetTrackOrFail(targetHandle);
    if (!source || !target || source == target || source == fakeReaper.trackWithoutNewSends)
    {
        return -1;
    }
    FakeProject* project = FindProjectOfTrack(source);
    if (project != FindProjectOfTrack(target))
    {
        ADD_FAILURE() << source->name << " can't send to a track of another project.";
        return -1;
    }
    FakeSend added = fakeReaper.newSend;
    added.source = source;
    added.target = target;
    project->sends.push_back(added);
    int position = (int)project->sends.size() - 1;
    std::vector<int> sends = FindSends(project, source, 0);
    int index = (int)(std::find(sends.begin(), sends.end(), position) - sends.begin());
    NotifyTrackListChange();
    return index;
}

static bool FakeRemoveTrackSend(MediaTrack* handle, int category, int index)
{
    FakeSend* send = GetSendOrFail(handle, category, index);
    if (!send)
    {
        return false;
    }
    DeleteFakeSend(send);
    return true;
}

static double FakeGetTrackSendInfo_Value(MediaTrack* handle, int category, int index, const char* name)
{
    FakeSend* send = GetSendOrFail(handle, category, index);
    if (!send)
    {
        return 0.;
    }
    if (!strcmp(name, "P_DESTTRACK"))
    {
        return ToValue(send->target);
    }
    if (!strcmp(name, "P_SRCTRACK"))
    {
        return ToValue(send->source);
    }
    if (!strcmp(name, "B_MUTE"))
    {
        return send->isMuted;
    }
    if (!strcmp(name, "I_SENDMODE"))
    {
        return send->mode;
    }
    if (!strcmp(name, "I_SRCCHAN"))
    {
        return send->sourceChannels;
    }
    if (!strcmp(name, "I_DSTCHAN"))
    {
        return send->targetChannels;
    }
    if (!strcmp(name, "D_VOL"))
    {
        return send->volume;
    }
    if (!strcmp(name, "I_MIDIFLAGS"))
    {
        return send->midiFlags;
    }
    ADD_FAILURE() << "The fake doesn't model the send value " << name;
    return 0.;
}

static bool
FakeGetSetTrackSendInfo_String(MediaTrack* handle, int category, int index, const char* name, char* text, bool isSet)
{
    FakeSend* send = GetSendOrFail(handle, category, index);
    if (!send)
    {
        return false;
    }
    if (strncmp(name, "P_EXT:", 6) != 0 || !name[6])
    {
        ADD_FAILURE() << "The fake doesn't model the send text " << name;
        return false;
    }
    if (!isSet)
    {
        std::map<std::string, std::string>::const_iterator found = send->texts.find(name + 6);
        strcpy(text, found == send->texts.end() ? "" : found->second.c_str());
        return found != send->texts.end();
    }
    fakeReaper.projectChangeCount++;
    if (text[0])
    {
        send->texts[name + 6] = text;
    }
    else
    {
        send->texts.erase(name + 6);
    }
    return true;
}

static bool FakeSetTrackSendInfo_Value(MediaTrack* handle, int category, int index, const char* name, double value)
{
    FakeSend* send = GetSendOrFail(handle, category, index);
    if (!send)
    {
        return false;
    }
    if (fakeReaper.isActionRunning && fakeReaper.notificationDepth > 0)
    {
        fakeReaper.nestedSendChanges++;
    }
    FakeSend changed = *send;
    bool isValid = true;
    if (!strcmp(name, "B_MUTE"))
    {
        changed.isMuted = value != 0.;
    }
    else if (!strcmp(name, "I_SENDMODE"))
    {
        changed.mode = (int)value;
        isValid = (changed.mode >= 0 && changed.mode <= 3) || changed.mode == 8;
    }
    else if (!strcmp(name, "I_SRCCHAN"))
    {
        changed.sourceChannels = (int)value;
        int offset = changed.sourceChannels & 1023;
        isValid = changed.sourceChannels == -1
               || (changed.sourceChannels >= 0 && offset + GetSourceChannelCount(&changed) <= 128);
    }
    else if (!strcmp(name, "I_DSTCHAN"))
    {
        changed.targetChannels = (int)value;
        isValid = changed.targetChannels >= 0 && (changed.targetChannels & 1023) < 128;
    }
    else if (!strcmp(name, "D_VOL"))
    {
        changed.volume = value;
    }
    else if (!strcmp(name, "I_MIDIFLAGS"))
    {
        changed.midiFlags = (int)value;
    }
    else
    {
        isValid = false;
    }
    if (!isValid)
    {
        ADD_FAILURE() << "The fake can't set the send value " << name << " to " << value;
        return false;
    }
    *send = std::move(changed);
    return true;
}

static int FakeGetProjExtState(ReaProject* handle, const char* extension, const char* key, char* value, int size)
{
    fakeReaper.stateReadCount++;
    const std::map<std::string, std::string>& state = GetProject(handle)->state[extension];
    std::map<std::string, std::string>::const_iterator found = state.find(key);
    snprintf(value, size, "%s", found == state.end() ? "" : found->second.c_str());
    return found != state.end();
}

static int FakeSetProjExtState(ReaProject* handle, const char* extension, const char* key, const char* value)
{
    std::map<std::string, std::string>& state = GetProject(handle)->state[extension];
    fakeReaper.projectChangeCount++;
    fakeReaper.stateWriteCount++;
    if (!key || !key[0])
    {
        state.clear();
    }
    else if (!value || !value[0])
    {
        state.erase(key);
    }
    else
    {
        state[key] = value;
    }
    return (int)state.size();
}

static const char* FakeGetExtState(const char* extension, const char* key)
{
    std::map<std::string, FakeSetting>::const_iterator found =
        fakeReaper.settings.find(std::string(extension) + "/" + key);
    return found == fakeReaper.settings.end() ? "" : found->second.value.c_str();
}

static void FakeSetExtState(const char* extension, const char* key, const char* value, bool isPersistent)
{
    fakeReaper.settings[std::string(extension) + "/" + key] = {value, isPersistent};
}

static void FakeShowConsoleMsg(const char* message)
{
    if (message[0])
    {
        fakeReaper.console += message;
    }
    else
    {
        fakeReaper.console.clear();
    }
}

static void FakePreventUIRefresh(int count)
{
    fakeReaper.refreshPreventionCount += count;
}

static void FakeUndo_BeginBlock()
{
    fakeReaper.undoBlockDepth++;
}

static void FakeUndo_EndBlock(const char*, int)
{
    fakeReaper.undoBlockDepth--;
}

static void* Fakeget_config_var(const char* name, int* size)
{
    bool isFound = !strcmp(name, "soloip") && fakeReaper.hasSoloInPlace;
    *size = isFound ? sizeof(fakeReaper.soloInPlace) : 0;
    return isFound ? &fakeReaper.soloInPlace : nullptr;
}

static int Fakeplugin_register(const char* type, void* pointer)
{
    std::vector<FakeRegistration>& registrations = fakeReaper.registrations;
    if (type[0] == '-')
    {
        for (int i = 0; i < (int)registrations.size(); i++)
        {
            if (registrations[i].type == type + 1 && registrations[i].pointer == pointer)
            {
                registrations.erase(registrations.begin() + i);
                return 1;
            }
        }
        ADD_FAILURE() << "There is nothing registered for " << type;
        return 0;
    }

    int commandId = 0;
    if (!strcmp(type, "custom_action"))
    {
        for (const FakeRegistration& other : registrations)
        {
            if (other.type == type
                && !strcmp(
                    ((custom_action_register_t*)other.pointer)->idStr,
                    ((custom_action_register_t*)pointer)->idStr
                ))
            {
                return 0;
            }
        }
        commandId = fakeReaper.nextCommandId++;
    }
    registrations.push_back({type, pointer, commandId});
    return commandId ? commandId : 1;
}

struct FakeFunction
{
    const char* name;
    void* pointer;
};

// The conversion checks the signature against the SDK.
#define FAKE(name) {#name, (void*)static_cast<decltype(name)>(Fake##name)}

static const FakeFunction FUNCTIONS[] = {
    FAKE(CountTracks),
    FAKE(CreateTrackSend),
    FAKE(EnumProjects),
    FAKE(GetExtState),
    FAKE(GetMasterTrack),
    FAKE(GetMediaTrackInfo_Value),
    FAKE(GetNumTracks),
    FAKE(GetParentTrack),
    FAKE(GetProjExtState),
    FAKE(GetSetMediaTrackInfo_String),
    FAKE(GetSetTrackSendInfo_String),
    FAKE(GetTrack),
    FAKE(GetTrackGUID),
    FAKE(GetTrackNumSends),
    FAKE(GetTrackSendInfo_Value),
    FAKE(GetTrackState),
    FAKE(InsertTrackAtIndex),
    FAKE(PreventUIRefresh),
    FAKE(RemoveTrackSend),
    FAKE(ReorderSelectedTracks),
    FAKE(SetExtState),
    FAKE(SetMediaTrackInfo_Value),
    FAKE(SetOnlyTrackSelected),
    FAKE(SetProjExtState),
    FAKE(SetTrackSelected),
    FAKE(SetTrackSendInfo_Value),
    FAKE(ShowConsoleMsg),
    FAKE(Undo_BeginBlock),
    FAKE(Undo_EndBlock),
    FAKE(get_config_var),
    FAKE(guidToString),
    FAKE(plugin_register),
    FAKE(stringToGuid),
};

void* GetFakeFunction(const char* name)
{
    if (fakeReaper.missingFunctions.count(name) > 0)
    {
        return nullptr;
    }
    for (const FakeFunction& function : FUNCTIONS)
    {
        if (!strcmp(function.name, name))
        {
            return function.pointer;
        }
    }
    return nullptr;
}

std::vector<std::string> GetFakeFunctionNames()
{
    std::vector<std::string> names;
    for (const FakeFunction& function : FUNCTIONS)
    {
        names.push_back(function.name);
    }
    return names;
}

void ResetFakeReaper()
{
    fakeReaper = FakeReaper();
    OpenFakeProject();
}

// REAPER's screen or undo history would stop working.
static void ExpectBalancedCalls()
{
    EXPECT_EQ(fakeReaper.refreshPreventionCount, 0);
    EXPECT_EQ(fakeReaper.undoBlockDepth, 0);
}

int LoadFakePlugin()
{
    reaper_plugin_info_t info = {REAPER_PLUGIN_VERSION, nullptr, Fakeplugin_register, GetFakeFunction};
    int result = REAPER_PLUGIN_ENTRYPOINT(nullptr, &info);
    NotifyTrackListChange();
    return result;
}

void UnloadFakePlugin()
{
    REAPER_PLUGIN_ENTRYPOINT(nullptr, nullptr);
}

void RestartFakeReaper()
{
    UnloadFakePlugin();
    std::map<std::string, FakeSetting> saved;
    for (const std::pair<const std::string, FakeSetting>& setting : fakeReaper.settings)
    {
        if (setting.second.isPersistent)
        {
            saved.insert(setting);
        }
    }
    fakeReaper.settings = saved;
    fakeReaper.soloInPlace = FakeReaper().soloInPlace;
    EXPECT_EQ(LoadFakePlugin(), 1);
}

void DeleteFakeSend(FakeSend* send)
{
    std::vector<FakeSend>& sends = FindProjectOfTrack(send->source)->sends;
    sends.erase(sends.begin() + (send - sends.data()));
    NotifyTrackListChange();
}

FakeProject* OpenFakeProject()
{
    fakeReaper.projects.emplace_back(new FakeProject());
    SwitchFakeProject(fakeReaper.projects.back().get());
    return fakeReaper.activeProject;
}

void SwitchFakeProject(FakeProject* project)
{
    fakeReaper.activeProject = project;
    NotifyAllTracks();
    NotifyTrackListChange();
}

std::unique_ptr<FakeProject> CloseFakeProject(FakeProject* project)
{
    EXPECT_NE(project, fakeReaper.activeProject);
    std::unique_ptr<FakeProject> closed;
    std::vector<std::unique_ptr<FakeProject>>& projects = fakeReaper.projects;
    for (int i = 0; i < (int)projects.size() && !closed; i++)
    {
        if (projects[i].get() != project)
        {
            continue;
        }
        closed = std::move(projects[i]);
        projects.erase(projects.begin() + i);
    }
    return closed;
}

void ReopenFakeProject(std::unique_ptr<FakeProject> project)
{
    // The tab is empty at first.
    FakeProject saved;
    std::swap(saved, *project);
    fakeReaper.projects.push_back(std::move(project));
    SwitchFakeProject(fakeReaper.projects.back().get());
    std::swap(saved, *fakeReaper.activeProject);
    NotifyTrackListChange();
}

FakeTrack* AddFakeTrack(const char* name, int folderDepth)
{
    FakeProject* project = fakeReaper.activeProject;
    FakeTrack* track = InsertTrack(project, (int)project->tracks.size(), name);
    track->folderDepth = folderDepth;
    NotifyTrackListChange();
    return track;
}

static bool HasTrackWithGuid(const FakeProject* project, const GUID* guid)
{
    for (const std::unique_ptr<FakeTrack>& track : project->tracks)
    {
        if (!memcmp(&track->guid, guid, sizeof(GUID)))
        {
            return true;
        }
    }
    return false;
}

static FakeTrack* AppendCopy(FakeProject* project, const FakeTrack* track)
{
    std::unique_ptr<FakeTrack> copy(new FakeTrack(*track));
    fakeReaper.incomingTrack = copy.get();
    NotifyTrack(copy.get());
    fakeReaper.incomingTrack = nullptr;
    if (HasTrackWithGuid(project, &copy->guid))
    {
        copy->guid.Data1 = fakeReaper.nextGuid++;
    }
    project->tracks.push_back(std::move(copy));
    return project->tracks.back().get();
}

FakeTrack* DuplicateFakeTrack(const FakeTrack* track)
{
    FakeProject* project = fakeReaper.activeProject;
    FakeTrack* copy = AppendCopy(project, track);
    int sendCount = (int)project->sends.size();
    for (int i = 0; i < sendCount; i++)
    {
        FakeSend send = project->sends[i];
        if (send.source != track && send.target != track)
        {
            continue;
        }
        send.source = send.source == track ? copy : send.source;
        send.target = send.target == track ? copy : send.target;
        project->sends.push_back(send);
    }
    NotifyTrackListChange();
    return copy;
}

void PasteFakeTracks(const std::vector<FakeTrack*>& tracks)
{
    FakeProject* project = fakeReaper.activeProject;
    std::vector<FakeSend> sends = FindProjectOfTrack(tracks[0])->sends;
    std::map<const FakeTrack*, FakeTrack*> copies;
    for (FakeTrack* track : tracks)
    {
        copies[track] = AppendCopy(project, track);
    }
    for (FakeSend& send : sends)
    {
        if (!copies.count(send.source) || !copies.count(send.target))
        {
            continue;
        }
        send.source = copies[send.source];
        send.target = copies[send.target];
        project->sends.push_back(send);
    }
    NotifyTrackListChange();
}

void DeleteFakeTrack(FakeTrack* track)
{
    FakeProject* project = fakeReaper.activeProject;
    for (int i = (int)project->sends.size() - 1; i >= 0; i--)
    {
        if (project->sends[i].source == track || project->sends[i].target == track)
        {
            project->sends.erase(project->sends.begin() + i);
        }
    }
    project->tracks.erase(project->tracks.begin() + FindTrackIndex(project, track));
    NotifyTrackListChange();
}

FakeSend* AddFakeSend(FakeTrack* source, FakeTrack* target)
{
    FakeCreateTrackSend((MediaTrack*)source, (MediaTrack*)target);
    return FindFakeSend(source, target);
}

void SoloFakeTrack(FakeTrack* track, bool isSoloed)
{
    track->solo = isSoloed ? 1 : 0;
    NotifyMasterSolo();
    NotifyTrack(track);
    ExpectBalancedCalls();
}

void MuteFakeTrack(FakeTrack* track, bool isMuted)
{
    track->isMuted = isMuted;
    NotifyMasterSolo();
    NotifyTrack(track);
    ExpectBalancedCalls();
}

static int FindCommand(const char* idStr)
{
    for (const FakeRegistration& registration : fakeReaper.registrations)
    {
        if (registration.type == "custom_action"
            && !strcmp(((custom_action_register_t*)registration.pointer)->idStr, idStr))
        {
            return registration.commandId;
        }
    }
    ADD_FAILURE() << "There is no action " << idStr;
    return 0;
}

void RunFakeAction(const char* idStr, int value)
{
    typedef bool (*Hook)(KbdSectionInfo*, int, int, int, int, HWND);
    int command = FindCommand(idStr);
    bool isHandled = false;
    fakeReaper.isActionRunning = true;
    for (const FakeRegistration& registration : fakeReaper.registrations)
    {
        if (registration.type == "hookcommand2" && !isHandled)
        {
            isHandled = ((Hook)registration.pointer)(nullptr, command, value, 0, 0, nullptr);
        }
    }
    fakeReaper.isActionRunning = false;
    EXPECT_TRUE(isHandled) << idStr;
    ExpectBalancedCalls();
}

int GetFakeToggleState(const char* idStr)
{
    typedef int (*Callback)(int);
    int command = FindCommand(idStr);
    for (const FakeRegistration& registration : fakeReaper.registrations)
    {
        if (registration.type != "toggleaction")
        {
            continue;
        }
        int state = ((Callback)registration.pointer)(command);
        if (state != -1)
        {
            return state;
        }
    }
    return -1;
}

FakeTrack* FindFakeTrack(const char* name)
{
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.activeProject->tracks)
    {
        if (track->name == name)
        {
            return track.get();
        }
    }
    return nullptr;
}

FakeTrack* GetFakeParent(const FakeTrack* track)
{
    FakeProject* project = FindProjectOfTrack(track);
    std::vector<int> levels = GetLevels(project);
    int index = FindTrackIndex(project, track);
    for (int i = index - 1; i >= 0; i--)
    {
        if (levels[i] < levels[index])
        {
            return project->tracks[i].get();
        }
    }
    return nullptr;
}

FakeSend* FindFakeSend(const FakeTrack* source, const FakeTrack* target)
{
    for (FakeSend& send : FindProjectOfTrack(source)->sends)
    {
        if (send.source == source && send.target == target)
        {
            return &send;
        }
    }
    return nullptr;
}

std::string GetFakeSendMutes(const FakeTrack* source, const FakeTrack* target)
{
    std::string mutes;
    for (const FakeSend& send : FindProjectOfTrack(source)->sends)
    {
        if (send.source == source && send.target == target)
        {
            mutes += send.isMuted ? "1" : "0";
        }
    }
    return mutes;
}

int CountFakeSends(const FakeTrack* source)
{
    return (int)FindSends(FindProjectOfTrack(source), source, 0).size();
}

int GetSourceChannelCount(const FakeSend* send)
{
    if (send->sourceChannels == -1)
    {
        return 0;
    }
    int count = send->sourceChannels >> 10;
    if (count == 0)
    {
        return 2;
    }
    return count == 1 ? 1 : count * 2;
}

bool HasFakeSendValidChannels(const FakeSend* send)
{
    int count = GetSourceChannelCount(send);
    int sourceOffset = send->sourceChannels & 1023;
    int targetOffset = send->targetChannels & 1023;
    bool isMixedToMono = (send->targetChannels & 1024) != 0;
    int targetCount = count == 1 ? 2 : count;
    if (isMixedToMono)
    {
        targetCount = 1;
    }
    return count > 0
        && sourceOffset + count <= send->source->channelCount
        && targetOffset + targetCount <= send->target->channelCount;
}

std::string GetFakeGuid(const FakeTrack* track)
{
    char text[64] = "";
    FakeguidToString(&track->guid, text);
    return text;
}
