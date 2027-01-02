#include "testing/fake_reaper.h"

#include <gtest/gtest.h>

#define INIT_ACTION   "AK5K_REASOLOTUS_INIT"
#define TOGGLE_ACTION "AK5K_REASOLOTUS"

class ReaSolotusTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ResetFakeReaper();
        kick = AddFakeTrack("Kick");
        snare = AddFakeTrack("Snare");
        ASSERT_EQ(LoadFakePlugin(), 1);
    }

    void TearDown() override
    {
        UnloadFakePlugin();
    }

    void initialize()
    {
        RunFakeAction(INIT_ACTION);
        mix = FindFakeTrack("Mix");
        solo = FindFakeTrack("Solo");
        ASSERT_TRUE(mix);
        ASSERT_TRUE(solo);
    }

    static FakeProject* project()
    {
        return fakeReaper.activeProject;
    }

    // Saves and closes the active project, and leaves an empty one.
    static std::unique_ptr<FakeProject> closeProject()
    {
        FakeProject* saved = fakeReaper.activeProject;
        OpenFakeProject();
        return CloseFakeProject(saved);
    }

    FakeTrack* kick = nullptr;
    FakeTrack* snare = nullptr;
    FakeTrack* mix = nullptr;
    FakeTrack* solo = nullptr;
};

TEST_F(ReaSolotusTest, InitPutsTheBusesAboveTheTracks)
{
    initialize();
    const FakeProject* project = fakeReaper.activeProject;
    ASSERT_EQ(project->tracks.size(), 4u);
    EXPECT_EQ(project->tracks[0].get(), solo);
    EXPECT_EQ(project->tracks[1].get(), mix);
    EXPECT_EQ(project->tracks[2].get(), kick);
    EXPECT_EQ(project->tracks[3].get(), snare);
}

TEST_F(ReaSolotusTest, InitSendsTracksToMixInsteadOfMaster)
{
    initialize();
    for (FakeTrack* track : {kick, snare})
    {
        SCOPED_TRACE(track->name);
        EXPECT_FALSE(track->sendsToParent);
        const FakeSend* send = FindFakeSend(track, mix);
        ASSERT_TRUE(send);
        EXPECT_FALSE(send->isMuted);
        EXPECT_EQ(GetSourceChannelCount(send), 2);
    }
}

TEST_F(ReaSolotusTest, InitSendsTracksToSoloMutedAndPostFx)
{
    initialize();
    for (FakeTrack* track : {kick, snare})
    {
        SCOPED_TRACE(track->name);
        const FakeSend* send = FindFakeSend(track, solo);
        ASSERT_TRUE(send);
        EXPECT_TRUE(send->isMuted);
        EXPECT_EQ(send->mode, 3);
        EXPECT_EQ(CountFakeSends(track), 2);
    }
}

TEST_F(ReaSolotusTest, InitMonitorsMixThroughSolo)
{
    initialize();
    const FakeSend* send = FindFakeSend(mix, solo);
    ASSERT_TRUE(send);
    EXPECT_FALSE(send->isMuted);
    EXPECT_FALSE(mix->sendsToParent);
    EXPECT_TRUE(solo->sendsToParent);
    EXPECT_EQ(CountFakeSends(mix), 1);
    EXPECT_EQ(CountFakeSends(solo), 0);
}

TEST_F(ReaSolotusTest, InitTellsToSetTheOutputOfMix)
{
    initialize();
    EXPECT_NE(fakeReaper.console.find("Remember to set output for Mix bus"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, InitSetsTheSoloModeToIgnoreRouting)
{
    initialize();
    EXPECT_EQ(fakeReaper.soloInPlace, 0);
}

TEST_F(ReaSolotusTest, SecondInitAddsNoTracksOrSends)
{
    initialize();
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(fakeReaper.activeProject->tracks.size(), 4u);
    EXPECT_EQ(fakeReaper.activeProject->sends.size(), 5u);
}

TEST_F(ReaSolotusTest, SecondInitAddsNewTracks)
{
    initialize();
    FakeTrack* bass = AddFakeTrack("Bass");
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(bass->sendsToParent);
    EXPECT_TRUE(FindFakeSend(bass, mix));
    EXPECT_TRUE(FindFakeSend(bass, solo));
}

TEST_F(ReaSolotusTest, SecondInitFollowsTheChannelCountOfMix)
{
    initialize();
    mix->channelCount = 4;
    kick->channelCount = 6;
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(solo->channelCount, 4);
    EXPECT_EQ(GetSourceChannelCount(FindFakeSend(mix, solo)), 4);
    EXPECT_EQ(GetSourceChannelCount(FindFakeSend(kick, mix)), 4);
    EXPECT_EQ(GetSourceChannelCount(FindFakeSend(kick, solo)), 4);
    EXPECT_EQ(GetSourceChannelCount(FindFakeSend(snare, mix)), 2);
}

TEST_F(ReaSolotusTest, InitReplacesAFolderWithSends)
{
    FakeTrack* drums = AddFakeTrack("Drums", 1);
    FakeTrack* tom = AddFakeTrack("Tom");
    FakeTrack* hat = AddFakeTrack("Hat", -1);
    FakeTrack* bass = AddFakeTrack("Bass");
    ASSERT_EQ(GetFakeParent(tom), drums);
    ASSERT_EQ(GetFakeParent(hat), drums);
    ASSERT_FALSE(GetFakeParent(bass));
    drums->channelCount = 4;
    tom->channelCount = 4;

    initialize();
    for (FakeTrack* track : {tom, hat})
    {
        SCOPED_TRACE(track->name);
        EXPECT_FALSE(GetFakeParent(track));
        EXPECT_FALSE(track->sendsToParent);
        EXPECT_TRUE(FindFakeSend(track, drums));
        EXPECT_TRUE(FindFakeSend(track, solo));
        EXPECT_FALSE(FindFakeSend(track, mix));
    }
    EXPECT_EQ(GetSourceChannelCount(FindFakeSend(tom, drums)), 4);
    EXPECT_EQ(GetSourceChannelCount(FindFakeSend(hat, drums)), 2);
    EXPECT_TRUE(FindFakeSend(drums, mix));
    EXPECT_TRUE(FindFakeSend(bass, mix));
    EXPECT_NE(fakeReaper.console.find("Folders not supported"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, EachProjectHasItsOwnBuses)
{
    initialize();
    const FakeProject* firstProject = fakeReaper.activeProject;
    const FakeTrack* firstMix = mix;

    OpenFakeProject();
    FakeTrack* vocals = AddFakeTrack("Vocals");
    initialize();
    EXPECT_NE(mix, firstMix);
    EXPECT_TRUE(FindFakeSend(vocals, mix));
    EXPECT_TRUE(FindFakeSend(vocals, solo));
    EXPECT_EQ(fakeReaper.activeProject->tracks.size(), 3u);
    EXPECT_EQ(firstProject->tracks.size(), 4u);
    EXPECT_EQ(firstProject->sends.size(), 5u);
}

TEST_F(ReaSolotusTest, ActionTogglesOnAndOff)
{
    initialize();
    EXPECT_EQ(GetFakeToggleState(TOGGLE_ACTION), 0);
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(GetFakeToggleState(TOGGLE_ACTION), 1);
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(GetFakeToggleState(TOGGLE_ACTION), 0);
    EXPECT_EQ(GetFakeToggleState(INIT_ACTION), -1);
}

TEST_F(ReaSolotusTest, ReleasedMidiButtonDoesNotRunTheActionsAgain)
{
    RunFakeAction(TOGGLE_ACTION, 127);
    RunFakeAction(TOGGLE_ACTION, 0);
    EXPECT_EQ(GetFakeToggleState(TOGGLE_ACTION), 1);

    RunFakeAction(INIT_ACTION, 127);
    fakeReaper.console.clear();
    RunFakeAction(INIT_ACTION, 0);
    EXPECT_EQ(fakeReaper.console, "");
}

TEST_F(ReaSolotusTest, SoloedTracksAreMonitoredInsteadOfMix)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(mix, solo)->isMuted);

    SoloFakeTrack(snare, true);
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(mix, solo)->isMuted);

    // The output of Mix never changes.
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, MixIsMonitoredAgainAfterTheLastUnsolo)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);
    SoloFakeTrack(snare, true);

    SoloFakeTrack(kick, false);
    EXPECT_TRUE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(mix, solo)->isMuted);

    SoloFakeTrack(snare, false);
    EXPECT_TRUE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
}

TEST_F(ReaSolotusTest, SoloedMixIsMonitoredTogetherWithSoloedTracks)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);
    SoloFakeTrack(mix, true);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, solo)->isMuted);
}

TEST_F(ReaSolotusTest, SoloAndMuteChangeNothingWhenTurnedOff)
{
    initialize();
    SoloFakeTrack(kick, true);
    MuteFakeTrack(snare, true);
    EXPECT_TRUE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, TurningOnAsksForInitInANewProject)
{
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(fakeReaper.console, "ReaSolotus: Initialize project \n");

    fakeReaper.console.clear();
    SoloFakeTrack(kick, true);
    MuteFakeTrack(kick, true);
    EXPECT_EQ(fakeReaper.console, "");
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(fakeReaper.console, "");
}

TEST_F(ReaSolotusTest, MutedTracksMuteTheirSendsExceptToSolo)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);

    MuteFakeTrack(kick, true);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, reverb)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutedTracksRestoreOnlyTheSendsThatTheyMuted)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    FakeTrack* delay = AddFakeTrack("Delay");
    AddFakeSend(kick, delay)->isMuted = true;
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    MuteFakeTrack(snare, true);

    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, reverb)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, delay)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheSendsAfterARestart)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    UnloadFakePlugin();

    ASSERT_EQ(LoadFakePlugin(), 1);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheSendsOfAProjectSavedWithVersion030)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb)->isMuted = true;
    FindFakeSend(kick, mix)->isMuted = true;
    FindFakeSend(snare, mix)->isMuted = true;
    kick->isMuted = true;
    snare->isMuted = true;
    fakeReaper.activeProject->state["ReaSolotus"]["mutedSends"] = GetFakeGuid(kick)
                                                                + ":"
                                                                + GetFakeGuid(mix)
                                                                + ","
                                                                + GetFakeGuid(reverb)
                                                                + ",;"
                                                                + GetFakeGuid(snare)
                                                                + ":"
                                                                + GetFakeGuid(mix)
                                                                + ",;#";

    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, reverb)->isMuted);
    MuteFakeTrack(snare, false);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, SecondInitSendsATrackThatWasMovedIntoAFolderToItsParent)
{
    initialize();
    kick->folderDepth = 1;
    snare->folderDepth = -1;
    ASSERT_EQ(GetFakeParent(snare), kick);
    ASSERT_FALSE(snare->sendsToParent);

    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(GetFakeParent(snare));
    EXPECT_FALSE(FindFakeSend(snare, mix));
    const FakeSend* send = FindFakeSend(snare, kick);
    ASSERT_TRUE(send);
    EXPECT_FALSE(send->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, mix));
}

TEST_F(ReaSolotusTest, SecondInitReplacesARestoredParentSendWithTheExistingSendToMix)
{
    initialize();
    kick->sendsToParent = true;
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(kick->sendsToParent);
    EXPECT_TRUE(FindFakeSend(kick, mix));
    EXPECT_EQ(CountFakeSends(kick), 2);
}

TEST_F(ReaSolotusTest, SecondInitRemovesEverySendToMixOfATrackInAFolder)
{
    initialize();
    AddFakeSend(snare, mix);
    kick->folderDepth = 1;
    snare->folderDepth = -1;
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(FindFakeSend(snare, mix));
    EXPECT_TRUE(FindFakeSend(snare, kick));
}

TEST_F(ReaSolotusTest, SecondInitKeepsTheSendToMixOfATrackInTheMixFolder)
{
    initialize();
    mix->folderDepth = 1;
    kick->folderDepth = -1;
    ASSERT_EQ(GetFakeParent(kick), mix);
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(GetFakeParent(kick));
    EXPECT_TRUE(FindFakeSend(kick, mix));
    EXPECT_EQ(CountFakeSends(kick), 2);
}

TEST_F(ReaSolotusTest, SecondInitSendsATrackInTheSoloFolderToMix)
{
    initialize();
    FakeTrack* bass = AddFakeTrack("Bass");
    solo->folderDepth = 1;
    snare->folderDepth = -1;
    ASSERT_EQ(GetFakeParent(snare), solo);
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(GetFakeParent(snare));
    EXPECT_TRUE(FindFakeSend(snare, mix));
    EXPECT_TRUE(FindFakeSend(bass, mix));
    EXPECT_TRUE(FindFakeSend(snare, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
}

TEST_F(ReaSolotusTest, InitReplacesNestedFoldersWithSends)
{
    OpenFakeProject();
    FakeTrack* outer = AddFakeTrack("Outer", 1);
    FakeTrack* inner = AddFakeTrack("Inner", 1);
    FakeTrack* child = AddFakeTrack("Child", -2);
    FakeTrack* next = AddFakeTrack("Next");
    ASSERT_EQ(GetFakeParent(child), inner);
    ASSERT_EQ(GetFakeParent(inner), outer);
    ASSERT_FALSE(GetFakeParent(next));

    initialize();
    std::string order;
    for (const std::unique_ptr<FakeTrack>& track : fakeReaper.activeProject->tracks)
    {
        SCOPED_TRACE(track->name);
        order += track->name + " ";
        EXPECT_FALSE(GetFakeParent(track.get()));
        EXPECT_EQ(track->sendsToParent, track.get() == solo);
    }
    EXPECT_EQ(order, "Solo Mix Outer Inner Child Next ");
    EXPECT_TRUE(FindFakeSend(child, inner));
    EXPECT_TRUE(FindFakeSend(child, solo));
    EXPECT_FALSE(FindFakeSend(child, mix));
    EXPECT_TRUE(FindFakeSend(inner, outer));
    EXPECT_FALSE(FindFakeSend(inner, mix));
    EXPECT_TRUE(FindFakeSend(outer, mix));
    EXPECT_TRUE(FindFakeSend(next, mix));
}

TEST_F(ReaSolotusTest, SoloKeepsTheChannelsOfTheSendToMix)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    FakeSend* send = FindFakeSend(kick, mix);
    send->sourceChannels = 1 << 10; // the left channel
    send->targetChannels = 1;
    SoloFakeTrack(kick, true);
    EXPECT_EQ(FindFakeSend(kick, mix)->sourceChannels, 1 << 10);
    EXPECT_EQ(FindFakeSend(kick, mix)->targetChannels, 1);
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheRightOneOfTwoSendsToTheSameTrack)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb)->isMuted = true; // by the user
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);

    MuteFakeTrack(kick, true);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "11");
    MuteFakeTrack(kick, false);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "10");
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheSendsFromADamagedList)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb)->isMuted = true;
    FindFakeSend(kick, mix)->isMuted = true;
    kick->isMuted = true;
    std::string* list = &fakeReaper.activeProject->state["ReaSolotus"]["mutedSends"];
    std::string complete = GetFakeGuid(kick) + ":" + GetFakeGuid(mix) + "," + GetFakeGuid(reverb) + ",;";
    *list = complete.substr(0, complete.size() - 10); // without the "#" at its end

    fakeReaper.console.clear();
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_NE(fakeReaper.console.find("damaged"), std::string::npos) << fakeReaper.console;
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, reverb)->isMuted);

    fakeReaper.console.clear();
    RunFakeAction(TOGGLE_ACTION);
    RunFakeAction(TOGGLE_ACTION);
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(fakeReaper.console.find("damaged"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, StoresMutedSendsSoThatVersion030CanReadThem)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb)->isMuted = true;
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    // That version finds no track for "0" and "1", and skips them.
    std::string kickTo = GetFakeGuid(kick) + ":";
    EXPECT_EQ(
        fakeReaper.activeProject->state["ReaSolotus"]["mutedSends"],
        kickTo + GetFakeGuid(mix) + ",0,;" + kickTo + GetFakeGuid(reverb) + ",1,;#"
    );
}

TEST_F(ReaSolotusTest, IgnoresGarbageInTheListOfMutedSends)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    std::string kickGuid = GetFakeGuid(kick);
    std::string mixGuid = GetFakeGuid(mix);
    std::string* list = &fakeReaper.activeProject->state["ReaSolotus"]["mutedSends"];
    for (const std::string& text : {
             std::string(":,;,;:#"),
             std::string("1,2,;#"),
             mixGuid + ",;#",
             kickGuid + "#",
             kickGuid + ":" + mixGuid.substr(0, 37) + "x,99999999999999999999,;#",
             kickGuid + ":" + std::string(100000, '{') + ",;",
             std::string(100000, ';'),
         })
    {
        SCOPED_TRACE(text.substr(0, 100));
        *list = text;
        SwitchFakeProject(fakeReaper.activeProject);
        MuteFakeTrack(kick, true);
        EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
        MuteFakeTrack(kick, false);
        EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    }
}

TEST_F(ReaSolotusTest, RemembersTheMutedSendsOfManyTracks)
{
    std::vector<FakeTrack*> tracks;
    tracks.reserve(40);
    for (int i = 0; i < 40; i++)
    {
        tracks.push_back(AddFakeTrack("Track"));
    }
    RunFakeAction(TOGGLE_ACTION);
    initialize();
    for (FakeTrack* track : tracks)
    {
        MuteFakeTrack(track, true);
    }
    for (FakeTrack* track : tracks)
    {
        AddFakeSend(track, snare); // that the callbacks after it mute, too
    }

    for (FakeTrack* track : tracks)
    {
        EXPECT_TRUE(FindFakeSend(track, mix)->isMuted);
        EXPECT_TRUE(FindFakeSend(track, snare)->isMuted);
        MuteFakeTrack(track, false);
        EXPECT_FALSE(FindFakeSend(track, mix)->isMuted);
        EXPECT_FALSE(FindFakeSend(track, snare)->isMuted);
    }
}

TEST_F(ReaSolotusTest, RemembersTheMutedSendsOfAnotherTab)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    FakeProject* first = fakeReaper.activeProject;
    FakeTrack* firstMix = mix;
    std::vector<FakeTrack*> tracks;
    tracks.reserve(40);
    OpenFakeProject();
    for (int i = 0; i < 40; i++)
    {
        tracks.push_back(AddFakeTrack("Track"));
    }
    initialize();
    FakeProject* second = fakeReaper.activeProject;
    for (FakeTrack* track : tracks)
    {
        MuteFakeTrack(track, true);
    }

    SwitchFakeProject(first);
    UnloadFakePlugin();
    ASSERT_EQ(LoadFakePlugin(), 1);
    MuteFakeTrack(kick, true);
    EXPECT_TRUE(FindFakeSend(kick, firstMix)->isMuted);
    for (FakeTrack* track : tracks)
    {
        track->isMuted = false;
    }
    SwitchFakeProject(second);
    for (FakeTrack* track : tracks)
    {
        EXPECT_FALSE(FindFakeSend(track, mix)->isMuted);
    }
}

TEST_F(ReaSolotusTest, SwitchingTabsKeepsTheMutedSendsOfBoth)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    FakeProject* first = fakeReaper.activeProject;
    FakeTrack* firstMix = mix;

    OpenFakeProject();
    FakeTrack* bass = AddFakeTrack("Bass");
    FakeTrack* vocals = AddFakeTrack("Vocals");
    initialize();
    MuteFakeTrack(vocals, true);
    FakeProject* second = fakeReaper.activeProject;
    SwitchFakeProject(first);
    bass->isMuted = true; // so that switching back adds to the list of the second project
    SwitchFakeProject(second);
    EXPECT_TRUE(FindFakeSend(bass, mix)->isMuted);
    MuteFakeTrack(vocals, false);
    EXPECT_FALSE(FindFakeSend(vocals, mix)->isMuted);

    SwitchFakeProject(first);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, firstMix)->isMuted);
}

TEST_F(ReaSolotusTest, OpeningAProjectInTheSameTabLoadsItsMutedSends)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    // REAPER keeps the project pointer, so this looks like the same project with other contents.
    fakeReaper.activeProject->state["ReaSolotus"]["mutedSends"] = GetFakeGuid(snare) + ":" + GetFakeGuid(mix) + ",0,;#";
    FindFakeSend(snare, mix)->isMuted = true;
    snare->isMuted = true;
    SwitchFakeProject(fakeReaper.activeProject);
    MuteFakeTrack(snare, false);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, MixIsMonitoredWhenTurnedOff)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, solo)->isMuted);
}

TEST_F(ReaSolotusTest, InitMonitorsMixAgain)
{
    initialize();
    FindFakeSend(mix, solo)->isMuted = true; // as 0.3.0 left it when it was turned off
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
}

TEST_F(ReaSolotusTest, TurningOnFollowsTheTracksThatAreSoloedOrMuted)
{
    initialize();
    SoloFakeTrack(kick, true);
    MuteFakeTrack(snare, true);
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(mix, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, mix)->isMuted);

    MuteFakeTrack(snare, false);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, TurningOnAndOffCoversEveryProject)
{
    initialize();
    FakeTrack* firstMix = mix;
    FakeTrack* firstSolo = solo;
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);
    MuteFakeTrack(snare, true);

    OpenFakeProject();
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_FALSE(FindFakeSend(firstMix, firstSolo)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, firstSolo)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, firstMix)->isMuted);

    RunFakeAction(TOGGLE_ACTION);
    EXPECT_TRUE(FindFakeSend(firstMix, firstSolo)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, firstSolo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, firstMix)->isMuted);
}

TEST_F(ReaSolotusTest, InitWhileTurnedOnFollowsTheMutedAndSoloedTracks)
{
    RunFakeAction(TOGGLE_ACTION);
    SoloFakeTrack(kick, true);
    MuteFakeTrack(snare, true);
    initialize();
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(mix, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, mix)->isMuted);
    MuteFakeTrack(snare, false);
    EXPECT_FALSE(FindFakeSend(snare, mix)->isMuted);
}

TEST_F(ReaSolotusTest, StaysOnOrOffAfterARestart)
{
    initialize();
    EXPECT_EQ(GetFakeToggleState(TOGGLE_ACTION), 0);
    for (int state : {1, 0})
    {
        RunFakeAction(TOGGLE_ACTION);
        RestartFakeReaper();
        EXPECT_EQ(GetFakeToggleState(TOGGLE_ACTION), state);
    }
}

TEST_F(ReaSolotusTest, StartingTurnedOnAddsNoBuses)
{
    RunFakeAction(TOGGLE_ACTION);
    fakeReaper.console.clear();
    RestartFakeReaper();
    OpenFakeProject();
    FakeTrack* vocals = AddFakeTrack("Vocals");
    SoloFakeTrack(vocals, true);
    MuteFakeTrack(vocals, true);
    EXPECT_EQ(fakeReaper.activeProject->tracks.size(), 1u);
    EXPECT_EQ(CountFakeSends(vocals), 0);
    EXPECT_TRUE(vocals->sendsToParent);
    EXPECT_EQ(fakeReaper.console, "");
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheSendsOfAProjectThatIsOpenedWhileTurnedOff)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    SoloFakeTrack(snare, true);
    FakeProject* saved = fakeReaper.activeProject;
    OpenFakeProject();
    std::unique_ptr<FakeProject> closed = CloseFakeProject(saved);
    RunFakeAction(TOGGLE_ACTION);

    ReopenFakeProject(std::move(closed));
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    SoloFakeTrack(snare, false);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
    EXPECT_TRUE(FindFakeSend(snare, solo)->isMuted);
}

TEST_F(ReaSolotusTest, SendsToSoloAreLeftToTheUserWhenTurnedOff)
{
    initialize();
    FindFakeSend(kick, solo)->isMuted = false;
    SoloFakeTrack(snare, true);
    SoloFakeTrack(snare, false);
    AddFakeTrack("Bass");
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
}

TEST_F(ReaSolotusTest, TurningOffRestoresTheSendsWithoutTheSoloBus)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    DeleteFakeTrack(solo);
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresASendWhoseIndexChanged)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb)->isMuted = true; // by the user
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    DeleteFakeSend(FindFakeSend(kick, reverb));
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "1");
    MuteFakeTrack(kick, false);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "0");
}

TEST_F(ReaSolotusTest, InitRoutesTheTracksToANewMixAfterMixWasDeleted)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    FakeTrack* click = AddFakeTrack("Click");
    click->hardwareOutputCount = 1;
    click->sendsToParent = false;
    AddFakeSend(snare, reverb);
    RunFakeAction(INIT_ACTION);
    DeleteFakeTrack(mix);
    fakeReaper.console.clear();

    initialize();
    for (FakeTrack* track : {kick, reverb})
    {
        SCOPED_TRACE(track->name);
        const FakeSend* send = FindFakeSend(track, mix);
        ASSERT_TRUE(send);
        EXPECT_FALSE(send->isMuted);
        EXPECT_EQ(CountFakeSends(track), 2);
    }
    EXPECT_FALSE(FindFakeSend(mix, solo)->isMuted);
    // These have another output, so only the user knows whether they belong in Mix.
    EXPECT_FALSE(FindFakeSend(snare, mix));
    EXPECT_FALSE(FindFakeSend(click, mix));
    EXPECT_NE(fakeReaper.console.find("no send to Mix"), std::string::npos) << fakeReaper.console;
    EXPECT_NE(fakeReaper.console.find("4 Snare\n"), std::string::npos) << fakeReaper.console;
    EXPECT_NE(fakeReaper.console.find("6 Click\n"), std::string::npos) << fakeReaper.console;
    EXPECT_EQ(fakeReaper.console.find("Kick"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, FirstInitNamesTheTracksWithoutAParentSend)
{
    kick->sendsToParent = false;
    initialize();
    // It was silent before, too, so it stays that way.
    EXPECT_FALSE(FindFakeSend(kick, mix));
    EXPECT_NE(fakeReaper.console.find("no send to Mix"), std::string::npos) << fakeReaper.console;
    EXPECT_NE(fakeReaper.console.find("3 Kick\n"), std::string::npos) << fakeReaper.console;
    EXPECT_EQ(fakeReaper.console.find("Snare"), std::string::npos) << fakeReaper.console;

    fakeReaper.console.clear();
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(fakeReaper.console.find("no send to Mix"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, InitReplacesTheParentSendOfATrackThatAlsoHasASidechainSendToItsParent)
{
    kick->folderDepth = 1;
    snare->folderDepth = -1;
    kick->channelCount = 4;
    FakeSend sidechains[] = {
        {snare, kick, false, 0,       0, 2, 1., 0, {}}, // to channels 3 and 4
        {snare, kick,  true, 0,       0, 0, 1., 0, {}}, // muted by the user
        {snare, kick, false, 0,      -1, 0, 1., 0, {}}, // only MIDI
        {snare, kick, false, 0, 1 << 10, 0, 1., 0, {}}, // only the left channel
        {snare, kick, false, 0,       0, 0, 0., 0, {}}, // turned down
    };
    std::vector<FakeSend>* sends = &fakeReaper.activeProject->sends;
    for (const FakeSend& sidechain : sidechains)
    {
        sends->push_back(sidechain);
    }

    initialize();
    EXPECT_FALSE(snare->sendsToParent);
    ASSERT_EQ(GetFakeSendMutes(snare, kick), "010000");
    const FakeSend* added = &(*sends)[0];
    for (const FakeSend& send : *sends)
    {
        if (send.source == snare && send.target == kick)
        {
            added = &send;
        }
    }
    EXPECT_EQ(added->targetChannels, 0);
    EXPECT_EQ(GetSourceChannelCount(added), 2);
}

TEST_F(ReaSolotusTest, SecondInitAddsNoSendForOneThatThePluginMuted)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    kick->sendsToParent = true;
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(GetFakeSendMutes(kick, mix), "1");
    MuteFakeTrack(kick, false);
    EXPECT_EQ(GetFakeSendMutes(kick, mix), "0");
}

TEST_F(ReaSolotusTest, SecondInitReplacesARestoredParentSendWhenTheSendToMixIsMuted)
{
    initialize();
    FindFakeSend(kick, mix)->isMuted = true;
    kick->sendsToParent = true;
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(kick->sendsToParent);
    EXPECT_EQ(GetFakeSendMutes(kick, mix), "10");
}

TEST_F(ReaSolotusTest, InitDoesNotDependOnThePreferencesForNewTracksAndSends)
{
    fakeReaper.newTrackVolume = 0.5;
    fakeReaper.newTrackSendsToParent = false;
    fakeReaper.newSend = {nullptr, nullptr, false, 1, -1, 0, 0.25, 31, {}};
    initialize();
    EXPECT_EQ(solo->volume, 1.);
    EXPECT_EQ(mix->volume, 1.);
    EXPECT_TRUE(solo->sendsToParent);
    EXPECT_FALSE(mix->sendsToParent);
    for (const FakeSend& send : fakeReaper.activeProject->sends)
    {
        SCOPED_TRACE(send.source->name + " to " + send.target->name);
        EXPECT_EQ(send.volume, 1.);
        EXPECT_EQ(send.mode, send.target == solo ? 3 : 0);
        EXPECT_EQ(send.midiFlags, 0);
        EXPECT_TRUE(HasFakeSendValidChannels(&send));
    }
}

struct ParentSendCase
{
    int childChannels;
    int parentChannels;
    int offset;
    int count;
    int expectedSource; // as I_SRCCHAN
    int expectedTarget; // as I_DSTCHAN
};

TEST_F(ReaSolotusTest, InitKeepsTheChannelsOfTheParentSend)
{
    const ParentSendCase cases[] = {
        {2, 2, 0, 0,       0,        0},
        {4, 4, 0, 0, 2 << 10,        0},
        {4, 2, 0, 0,       0,        0}, // the parent track has no room for more
        {2, 4, 2, 0,       0,        2}, // a sidechain
        {4, 8, 2, 2,       0,        2},
        {6, 8, 4, 0, 2 << 10,        4},
        {2, 4, 1, 0,       0,        1},
        {2, 4, 3, 1, 1 << 10, 3 | 1024}, // one channel to one channel
        {4, 4, 3, 0, 1 << 10, 3 | 1024},
        {4, 8, 0, 3, 2 << 10,        0}, // a send can't have 3 channels
        {4, 4, 1, 3,       0,        1},
    };
    for (const ParentSendCase& parentSend : cases)
    {
        SCOPED_TRACE(testing::Message() << "case " << &parentSend - cases);
        OpenFakeProject();
        FakeTrack* parent = AddFakeTrack("Parent", 1);
        FakeTrack* child = AddFakeTrack("Child", -1);
        parent->channelCount = parentSend.parentChannels;
        child->channelCount = parentSend.childChannels;
        child->parentSendOffset = parentSend.offset;
        child->parentSendCount = parentSend.count;
        initialize();
        const FakeSend* send = FindFakeSend(child, parent);
        ASSERT_TRUE(send);
        EXPECT_EQ(send->sourceChannels, parentSend.expectedSource);
        EXPECT_EQ(send->targetChannels, parentSend.expectedTarget);
        EXPECT_TRUE(HasFakeSendValidChannels(send));

        // The same folder again finds the send from the first time.
        child->sendsToParent = true;
        parent->folderDepth = 1;
        child->folderDepth = -1;
        RunFakeAction(INIT_ACTION);
        EXPECT_EQ(GetFakeSendMutes(child, parent), "0");
    }
}

TEST_F(ReaSolotusTest, InitKeepsTheOutputOfATrackThatReaperAddsNoSendsTo)
{
    FakeTrack* drums = AddFakeTrack("Drums", 1);
    FakeTrack* tom = AddFakeTrack("Tom");
    FakeTrack* hat = AddFakeTrack("Hat", -1);
    fakeReaper.trackWithoutNewSends = tom;
    initialize();
    EXPECT_TRUE(tom->sendsToParent);
    EXPECT_EQ(GetFakeParent(tom), drums);
    EXPECT_NE(fakeReaper.console.find(":\n6 Tom\nReaSolotus"), std::string::npos) << fakeReaper.console;
    EXPECT_FALSE(hat->sendsToParent);
    EXPECT_TRUE(FindFakeSend(hat, drums));
    EXPECT_TRUE(FindFakeSend(drums, mix));

    fakeReaper.trackWithoutNewSends = nullptr;
    fakeReaper.console.clear();
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(tom->sendsToParent);
    EXPECT_FALSE(GetFakeParent(tom));
    EXPECT_EQ(GetFakeSendMutes(tom, drums), "0");
    EXPECT_EQ(GetFakeSendMutes(hat, drums), "0");
    EXPECT_EQ(fakeReaper.console.find("Tom"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, InitKeepsTheSendToMixOfATrackThatItCannotSendToItsNewParent)
{
    initialize();
    kick->folderDepth = 1;
    snare->folderDepth = -1;
    fakeReaper.trackWithoutNewSends = snare;
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(GetFakeSendMutes(snare, mix), "0");
}

TEST_F(ReaSolotusTest, SecondInitAddsTheSendToAParentThatHasOnlyASidechainFromTheTrack)
{
    initialize();
    AddFakeSend(snare, kick)->isMuted = true;
    kick->folderDepth = 1;
    snare->folderDepth = -1;
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(GetFakeSendMutes(snare, kick), "10");
    EXPECT_FALSE(FindFakeSend(snare, mix));
}

TEST_F(ReaSolotusTest, SecondInitKeepsATrackSilentWhoseSendToMixTheUserMuted)
{
    initialize();
    FindFakeSend(snare, mix)->isMuted = true;
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(GetFakeSendMutes(snare, mix), "1");

    kick->folderDepth = 1;
    snare->folderDepth = -1;
    RunFakeAction(INIT_ACTION);
    EXPECT_FALSE(FindFakeSend(snare, kick));
    EXPECT_EQ(GetFakeSendMutes(snare, mix), "1");
}

TEST_F(ReaSolotusTest, SoloIgnoresRoutingAsLongAsThePluginIsOn)
{
    initialize();
    RestartFakeReaper();
    EXPECT_EQ(fakeReaper.soloInPlace, 1); // the user's setting, while the plugin is off
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(fakeReaper.soloInPlace, 0);
    RestartFakeReaper();
    EXPECT_EQ(fakeReaper.soloInPlace, 0);
    EXPECT_EQ(fakeReaper.console.find("solo mode"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, TellsWhenItCannotSetTheSoloMode)
{
    fakeReaper.hasSoloInPlace = false;
    initialize();
    EXPECT_NE(fakeReaper.console.find("solo mode"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, TellsAtOnceWhenTheListOfMutedSendsIsDamaged)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    std::string* list = &fakeReaper.activeProject->state["ReaSolotus"]["mutedSends"];
    list->resize(list->size() - 1); // without the "#" at its end
    fakeReaper.console.clear();
    SwitchFakeProject(fakeReaper.activeProject);
    EXPECT_NE(fakeReaper.console.find("damaged"), std::string::npos) << fakeReaper.console;

    fakeReaper.console.clear();
    SwitchFakeProject(fakeReaper.activeProject);
    EXPECT_EQ(fakeReaper.console, "");
}

TEST_F(ReaSolotusTest, InitChangesNoSendsFromTheCallbacksThatItCauses)
{
    kick->hardwareOutputCount = 1;
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    SoloFakeTrack(snare, true);
    initialize();
    EXPECT_EQ(fakeReaper.nestedSendChanges, 0);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_FALSE(FindFakeSend(snare, solo)->isMuted);
}

TEST_F(ReaSolotusTest, InitKeepsTheTrackSelection)
{
    snare->isSelected = true;
    fakeReaper.activeProject->master.isSelected = true;
    initialize();
    EXPECT_FALSE(solo->isSelected);
    EXPECT_FALSE(mix->isSelected);
    EXPECT_FALSE(kick->isSelected);
    EXPECT_TRUE(snare->isSelected);
    EXPECT_TRUE(fakeReaper.activeProject->master.isSelected);
}

TEST_F(ReaSolotusTest, InitTellsWhenThePluginIsOff)
{
    initialize();
    EXPECT_NE(fakeReaper.console.find("It is off"), std::string::npos) << fakeReaper.console;
    RunFakeAction(TOGGLE_ACTION);
    fakeReaper.console.clear();
    RunFakeAction(INIT_ACTION);
    EXPECT_EQ(fakeReaper.console.find("It is off"), std::string::npos) << fakeReaper.console;
}

TEST_F(ReaSolotusTest, UnmutingADuplicateRestoresItsSends)
{
    initialize();
    FakeTrack* delay = AddFakeTrack("Delay");
    AddFakeSend(kick, delay)->isMuted = true; // by the user
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    FakeTrack* copy = DuplicateFakeTrack(kick);
    EXPECT_TRUE(FindFakeSend(copy, mix)->isMuted);

    MuteFakeTrack(copy, false);
    EXPECT_FALSE(FindFakeSend(copy, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(copy, delay)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, delay)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingAPastedTrackRestoresItsSends)
{
    initialize();
    FakeTrack* delay = AddFakeTrack("Delay");
    AddFakeSend(kick, delay)->isMuted = true; // by the user
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    MuteFakeTrack(snare, true);

    for (bool isOn : {true, false})
    {
        SCOPED_TRACE(isOn);
        if (!isOn)
        {
            std::unique_ptr<FakeProject> closed = closeProject();
            RunFakeAction(TOGGLE_ACTION);
            ReopenFakeProject(std::move(closed));
        }
        FakeProject* source = project();
        OpenFakeProject();
        PasteFakeTracks({kick, snare, delay, mix, solo});
        FakeTrack* pasted = FindFakeTrack("Kick");
        EXPECT_TRUE(FindFakeSend(pasted, FindFakeTrack("Mix"))->isMuted);
        MuteFakeTrack(pasted, false);
        EXPECT_FALSE(FindFakeSend(pasted, FindFakeTrack("Mix"))->isMuted);
        EXPECT_TRUE(FindFakeSend(pasted, FindFakeTrack("Delay"))->isMuted);
        EXPECT_TRUE(FindFakeSend(FindFakeTrack("Snare"), FindFakeTrack("Mix"))->isMuted);
        SwitchFakeProject(source);
    }
}

TEST_F(ReaSolotusTest, UnmutingKeepsTheUsersMutedSendAfterAnotherOneWasRemoved)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb);
    AddFakeSend(kick, reverb);
    project()->sends.back().isMuted = true; // by the user
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    DeleteFakeSend(FindFakeSend(kick, reverb));
    // The list has no entry for it anymore, which would unmute the other one in an older version.
    EXPECT_EQ(project()->state["ReaSolotus"]["mutedSends"], GetFakeGuid(kick) + ":" + GetFakeGuid(mix) + ",0,;#");
    MuteFakeTrack(kick, false);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "1");
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, MarkersDecideWhenTheListDoesNotFitTheSends)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    for (int i = 0; i < 3; i++)
    {
        AddFakeSend(kick, reverb);
    }
    project()->sends[project()->sends.size() - 2].isMuted = true; // by the user
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    std::unique_ptr<FakeProject> closed = closeProject();
    // The user removes the first of the three sends without the plugin.
    closed->sends.erase(closed->sends.end() - 3);
    ReopenFakeProject(std::move(closed));

    std::string kickTo = GetFakeGuid(kick) + ":";
    std::string expected = kickTo + GetFakeGuid(mix) + ",0,;" + kickTo + GetFakeGuid(reverb) + ",1,;#";
    EXPECT_EQ(project()->state["ReaSolotus"]["mutedSends"], expected);
    MuteFakeTrack(kick, false);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "10");
}

TEST_F(ReaSolotusTest, UnmutingRestoresAsManySendsAsVersion030Muted)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb);
    AddFakeSend(kick, reverb);
    for (FakeSend& send : project()->sends)
    {
        if (send.target == reverb)
        {
            send.isMuted = true;
        }
    }
    kick->isMuted = true;
    project()->state["ReaSolotus"]["mutedSends"] = GetFakeGuid(kick) + ":" + GetFakeGuid(reverb) + ",;#";
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, false);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "01");
}

TEST_F(ReaSolotusTest, KeepsASendMutedThatTheUserUnmutedAndMutedAgain)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    std::unique_ptr<FakeProject> closed = closeProject();
    RunFakeAction(TOGGLE_ACTION);
    ReopenFakeProject(std::move(closed));

    FindFakeSend(kick, mix)->isMuted = false;
    AddFakeTrack("Bass"); // REAPER repeats the states of the tracks
    FindFakeSend(kick, mix)->isMuted = true;
    MuteFakeTrack(kick, false);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, KeepsASendMutedThatTheUserMutedWithAnOlderVersion)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    // That version unmutes the sends in its list, and knows nothing about the texts of the sends.
    std::unique_ptr<FakeProject> closed = closeProject();
    kick->isMuted = false;
    for (FakeSend& send : closed->sends)
    {
        if (send.source == kick && send.target == mix)
        {
            send.isMuted = false;
        }
    }
    closed->state["ReaSolotus"]["mutedSends"] = "#";

    ReopenFakeProject(std::move(closed));
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, reverb)->isMuted);
    MuteFakeTrack(kick, true);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, reverb)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresASendThatAnOlderVersionMuted)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb);
    FakeSend* send = FindFakeSend(kick, reverb);
    ASSERT_TRUE(send->isMuted);
    send->texts.clear();
    std::unique_ptr<FakeProject> closed = closeProject();
    ReopenFakeProject(std::move(closed));
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, reverb)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheSendsOfAnOlderCopyOfTheProject)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    std::unique_ptr<FakeProject> closed = closeProject();
    for (FakeSend& send : closed->sends)
    {
        send.texts.clear(); // so that only the list is the same
    }
    ReopenFakeProject(std::move(closed));
    AddFakeTrack("Bass");
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingRestoresTheSendsThatADamagedListLacks)
{
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    FakeTrack* delay = AddFakeTrack("Delay");
    AddFakeSend(kick, reverb);
    AddFakeSend(kick, delay)->isMuted = true; // by the user
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    std::string* list = &project()->state["ReaSolotus"]["mutedSends"];
    std::string complete = *list;
    list->resize(list->size() - 20);
    SwitchFakeProject(project());
    EXPECT_EQ(*list, complete);
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_FALSE(FindFakeSend(kick, reverb)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, delay)->isMuted);
}

TEST_F(ReaSolotusTest, UnmutingAfterUndoRestoresTheSendsWithoutTheList)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    std::vector<FakeSend> sends = project()->sends;
    MuteFakeTrack(kick, false);
    // Undo brings back the track and its sends, and not always the state of extensions.
    project()->sends = sends;
    kick->isMuted = true;
    SwitchFakeProject(project());
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, StoresNothingWhenNoSendChanges)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    fakeReaper.projectChangeCount = 0;
    MuteFakeTrack(kick, true);
    AddFakeTrack("Bass");
    SwitchFakeProject(project());
    MuteFakeTrack(snare, false);
    EXPECT_EQ(fakeReaper.projectChangeCount, 0);

    // Also opening a project of an older version doesn't change it.
    std::unique_ptr<FakeProject> closed = closeProject();
    for (FakeSend& send : closed->sends)
    {
        send.texts.clear();
    }
    fakeReaper.projectChangeCount = 0;
    ReopenFakeProject(std::move(closed));
    EXPECT_EQ(fakeReaper.projectChangeCount, 0);
}

// REAPER repeats the states of all tracks after every change of the tracks or sends.
TEST_F(ReaSolotusTest, RepeatedStatesOfMoreTracksDoNotReadMoreOfTheProject)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    fakeReaper.stateReadCount = 0;
    SwitchFakeProject(project());
    int readCount = fakeReaper.stateReadCount;

    for (int i = 0; i < 20; i++)
    {
        MuteFakeTrack(AddFakeTrack("Tom"), true);
    }
    fakeReaper.stateReadCount = 0;
    SwitchFakeProject(project());
    EXPECT_EQ(fakeReaper.stateReadCount, readCount);
}

TEST_F(ReaSolotusTest, TurningOnAndOffStoresTheListOnce)
{
    AddFakeTrack("Bass");
    initialize();
    for (const char* name : {"Kick", "Snare", "Bass"})
    {
        MuteFakeTrack(FindFakeTrack(name), true);
    }
    fakeReaper.stateWriteCount = 0;
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(fakeReaper.stateWriteCount, 1);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);

    fakeReaper.stateWriteCount = 0;
    RunFakeAction(TOGGLE_ACTION);
    EXPECT_EQ(fakeReaper.stateWriteCount, 1);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
}

TEST_F(ReaSolotusTest, FollowsASoloBusThatIsReplaced)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    MuteFakeTrack(kick, false);
    DeleteFakeTrack(solo);
    initialize();
    MuteFakeTrack(kick, true);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_EQ(GetFakeSendMutes(kick, solo), "1");
    MuteFakeTrack(kick, false);
    SoloFakeTrack(kick, true);
    EXPECT_FALSE(FindFakeSend(kick, solo)->isMuted);
}

TEST_F(ReaSolotusTest, WorksWithoutTextsOfSends)
{
    UnloadFakePlugin();
    fakeReaper.missingFunctions.insert("GetSetTrackSendInfo_String");
    ASSERT_EQ(LoadFakePlugin(), 1);
    initialize();
    FakeTrack* reverb = AddFakeTrack("Reverb");
    AddFakeSend(kick, reverb)->isMuted = true; // by the user
    AddFakeSend(kick, reverb);
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    AddFakeTrack("Bass");
    MuteFakeTrack(kick, false);
    EXPECT_FALSE(FindFakeSend(kick, mix)->isMuted);
    EXPECT_EQ(GetFakeSendMutes(kick, reverb), "10");
}

TEST_F(ReaSolotusTest, IgnoresATrackThatIsNotInTheProjectYet)
{
    initialize();
    RunFakeAction(TOGGLE_ACTION);
    MuteFakeTrack(kick, true);
    FakeTrack* copy = DuplicateFakeTrack(snare); // while the list has an entry
    EXPECT_FALSE(FindFakeSend(copy, mix)->isMuted);
    copy = DuplicateFakeTrack(kick);
    EXPECT_TRUE(FindFakeSend(copy, mix)->isMuted);
    EXPECT_TRUE(FindFakeSend(kick, mix)->isMuted);
}
