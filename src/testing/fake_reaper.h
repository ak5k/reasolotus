#pragma once

#include <WDL/wdltypes.h>
//
#include <reaper_plugin.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

struct FakeTrack
{
    GUID guid = {};
    std::string name;
    int channelCount = 2;
    int folderDepth = 0; // as I_FOLDERDEPTH: 1 opens a folder, -1 closes one after this track, -2 closes two
    int solo = 0;        // as I_SOLO
    bool isMuted = false;
    bool isSelected = false;
    bool isSoloDefeated = false;
    bool sendsToParent = true; // to the master track, when it is not in a folder
    int parentSendOffset = 0;  // as C_MAINSEND_OFFS
    int parentSendCount = 0;   // as C_MAINSEND_NCH
    int hardwareOutputCount = 0;
    double volume = 1.;
};

struct FakeSend
{
    FakeTrack* source;
    FakeTrack* target;
    bool isMuted;
    int mode;           // as I_SENDMODE
    int sourceChannels; // as I_SRCCHAN
    int targetChannels; // as I_DSTCHAN
    double volume;
    int midiFlags;                            // as I_MIDIFLAGS
    std::map<std::string, std::string> texts; // as P_EXT:key
};

struct FakeProject
{
    FakeTrack master;
    std::vector<std::unique_ptr<FakeTrack>> tracks;
    std::vector<FakeSend> sends;                                     // in the order of their creation
    std::map<std::string, std::map<std::string, std::string>> state; // by extension and key
};

struct FakeSetting
{
    std::string value;
    bool isPersistent; // or lost when REAPER quits
};

struct FakeRegistration
{
    std::string type;
    void* pointer;
    int commandId; // of an action, otherwise 0
};

// Models what the comments of the REAPER SDK say, and what REAPER 7.86 does:
// - A new send is unmuted, and gets its volume, mode, and channels from the preferences, as a new track does. The sends
// of a track are in the order of their target tracks.
// - Loading the plugin and a change of the tracks, folders, sends, or active project call SetTrackListChange() and then
//   repeat the mute and solo state of every track, also while the plugin is still in the API call that made the change.
//   A new active project repeats the states once before that, too.
// - The setting "soloip" is an int, global and not part of the project. REAPER doesn't save a change in memory.
// - The texts of a send stay with it when its track is duplicated, copied, saved, or changed by undo and redo. A track
// that
//   is pasted into another project keeps its GUID when no track there has it, and only the sends to the tracks that are
//   pasted with it.
// - A track that is duplicated or pasted first repeats its states before it is in the project. It has no GUID and no
// sends
//   then.
// - A change of a send calls nothing, except for adding and removing one.
// These are assumptions:
// - A track can't send to itself.
// - ReorderSelectedTracks() moves the children of a folder with it, puts a track in the folder of the track that it
//   goes above, and turns a folder without children into a normal track.
// A call that breaks a rule of the SDK, or that the fake doesn't model, fails the test.
struct FakeReaper
{
    std::vector<std::unique_ptr<FakeProject>> projects;
    FakeProject* activeProject = nullptr;
    const FakeTrack* incomingTrack = nullptr; // that is not in the project yet
    std::string console;
    std::map<std::string, FakeSetting> settings; // of SetExtState(), by "extension/key"
    int soloInPlace = 1;                         // the default solo mode, 0 ignores routing
    bool hasSoloInPlace = true;                  // whether REAPER knows that setting
    // The user's preferences for new tracks and sends, which the API functions follow
    double newTrackVolume = 1.;
    bool newTrackSendsToParent = true;
    FakeSend newSend = {nullptr, nullptr, false, 0, 0, 0, 1., 0, {}};

    const FakeTrack* trackWithoutNewSends = nullptr; // CreateTrackSend() fails for it
    std::set<std::string> missingFunctions;          // that this version of REAPER doesn't have
    std::vector<FakeRegistration> registrations;

    int nextCommandId = 50000;
    int nextGuid = 1;
    int projectChangeCount = 0; // that the plugin made with the functions that store its own state in the project
    int stateReadCount = 0;     // of GetProjExtState()
    int stateWriteCount = 0;    // of SetProjExtState()
    int refreshPreventionCount = 0;
    bool isActionRunning = false;
    int notificationDepth = 0;
    int nestedSendChanges = 0; // that the plugin made from callbacks during its own action
    int undoBlockDepth = 0;
};

extern FakeReaper fakeReaper;

// Starts with one empty project.
void ResetFakeReaper();

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* rec);

// Call the entry point as REAPER does.
int LoadFakePlugin();
void UnloadFakePlugin();
void RestartFakeReaper(); // with the same projects
void* GetFakeFunction(const char* name);
std::vector<std::string> GetFakeFunctionNames();

// What the user does. The changes are in the active project.
FakeProject* OpenFakeProject();                                      // in a new tab, which becomes the active one
void SwitchFakeProject(FakeProject* project);                        // to its tab
std::unique_ptr<FakeProject> CloseFakeProject(FakeProject* project); // saves it; another one has to be active
void ReopenFakeProject(std::unique_ptr<FakeProject> project);        // in a new tab, which becomes the active one
FakeTrack* AddFakeTrack(const char* name, int folderDepth = 0);
FakeTrack* DuplicateFakeTrack(const FakeTrack* track);       // below the others
void PasteFakeTracks(const std::vector<FakeTrack*>& tracks); // of any project, into the active one
void DeleteFakeTrack(FakeTrack* track);
FakeSend* AddFakeSend(FakeTrack* source, FakeTrack* target); // valid until the next change of the sends
void DeleteFakeSend(FakeSend* send);
void SoloFakeTrack(FakeTrack* track, bool isSoloed);
void MuteFakeTrack(FakeTrack* track, bool isMuted);
// The value is 63 for a key or a button in REAPER, and 0 when a MIDI CC button is released.
void RunFakeAction(const char* idStr, int value = 63);

// The on/off state that the action list shows, or -1 for none
int GetFakeToggleState(const char* idStr);

// Null when there is none. The sends are valid until the next change of the sends.
FakeTrack* FindFakeTrack(const char* name);
FakeTrack* GetFakeParent(const FakeTrack* track);
FakeSend* FindFakeSend(const FakeTrack* source, const FakeTrack* target);
std::string GetFakeSendMutes(const FakeTrack* source, const FakeTrack* target); // "1" or "0" for each send to it
int CountFakeSends(const FakeTrack* source);
int GetSourceChannelCount(const FakeSend* send);
bool HasFakeSendValidChannels(const FakeSend* send); // otherwise REAPER sends silence
std::string GetFakeGuid(const FakeTrack* track);
