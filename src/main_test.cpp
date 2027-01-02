#include "testing/fake_reaper.h"

#include <gtest/gtest.h>

TEST(PluginEntryTest, LoadRegistersTheActionsAndTheSurface)
{
    ResetFakeReaper();
    EXPECT_EQ(StartFakePlugin(), 1);
    EXPECT_EQ(CountFakeRegistrations("custom_action"), 2);
    EXPECT_EQ(CountFakeRegistrations("hookcommand2"), 1);
    EXPECT_EQ(CountFakeRegistrations("toggleaction"), 1);
    EXPECT_EQ(CountFakeRegistrations("csurf_inst"), 1);
    EXPECT_EQ(fakeHost.console, "");
    UnloadFakePlugin();
}

TEST(PluginEntryTest, UnloadUnregistersEverything)
{
    ResetFakeReaper();
    ASSERT_EQ(StartFakePlugin(), 1);
    ASSERT_FALSE(fakeHost.registrations.empty());
    UnloadFakePlugin();
    for (const FakeRegistration& registration : fakeHost.registrations)
    {
        ADD_FAILURE() << registration.type << " is still registered.";
    }
}

TEST(PluginEntryTest, LoadNamesTheFunctionThatReaperLacks)
{
    for (const std::string& name : GetFakeFunctionNames())
    {
        if (name == "GetSetTrackSendInfo_String") // which older versions lack
        {
            continue;
        }
        SCOPED_TRACE(name);
        ResetFakeReaper();
        fakeHost.missingFunctions.insert(name);
        EXPECT_EQ(StartFakePlugin(), 1); // idle
        EXPECT_TRUE(fakeHost.registrations.empty());
        UnloadFakePlugin();
        if (name == "ShowConsoleMsg") // which reports the others, so nothing can report it
        {
            continue;
        }
        EXPECT_NE(fakeHost.console.find("\"" + name + "\""), std::string::npos) << fakeHost.console;
    }
}

TEST(PluginEntryTest, LoadsWithoutAFunctionThatThePluginDoesNotUse)
{
    ResetFakeReaper();
    ASSERT_FALSE(GetFakeFunction("TrackFX_GetCount"));
    EXPECT_EQ(StartFakePlugin(), 1);
    UnloadFakePlugin();
}

TEST(PluginEntryTest, StaysIdleInAnIncompatibleHost)
{
    ResetFakeReaper();
    reaper_plugin_info_t info = {REAPER_PLUGIN_VERSION + 1, nullptr, nullptr, GetFakeFunction};
    EXPECT_EQ(REAPER_PLUGIN_ENTRYPOINT(nullptr, &info), 1);
    EXPECT_TRUE(fakeHost.registrations.empty());
}

TEST(PluginEntryTest, SecondCopyOfThePluginStaysIdle)
{
    for (const char* taken : {"AK5K_REASOLOTUS", "AK5K_REASOLOTUS_INIT"})
    {
        SCOPED_TRACE(taken);
        ResetFakeReaper();
        fakeHost.registrations.push_back({"custom_action", nullptr, taken, "ReaSolotus", 1});
        EXPECT_EQ(StartFakePlugin(), 1); // REAPER would crash when it quits after a 0
        EXPECT_EQ(fakeHost.registrations.size(), 1u);
        EXPECT_NE(fakeHost.console.find("already loaded"), std::string::npos) << fakeHost.console;
        UnloadFakePlugin();
        EXPECT_EQ(fakeHost.registrations.size(), 1u);
    }
}
