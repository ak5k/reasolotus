#include "testing/fake_reaper.h"

#include <gtest/gtest.h>

static int CountRegistrations(const char* type)
{
    int count = 0;
    for (const FakeRegistration& registration : fakeReaper.registrations)
    {
        if (registration.type == type)
        {
            count++;
        }
    }
    return count;
}

TEST(PluginEntryTest, LoadRegistersTheActionsAndTheSurface)
{
    ResetFakeReaper();
    EXPECT_EQ(LoadFakePlugin(), 1);
    EXPECT_EQ(CountRegistrations("custom_action"), 2);
    EXPECT_EQ(CountRegistrations("hookcommand2"), 1);
    EXPECT_EQ(CountRegistrations("toggleaction"), 1);
    EXPECT_EQ(CountRegistrations("csurf_inst"), 1);
    EXPECT_EQ(fakeReaper.console, "");
    UnloadFakePlugin();
}

TEST(PluginEntryTest, UnloadUnregistersEverything)
{
    ResetFakeReaper();
    ASSERT_EQ(LoadFakePlugin(), 1);
    ASSERT_FALSE(fakeReaper.registrations.empty());
    UnloadFakePlugin();
    for (const FakeRegistration& registration : fakeReaper.registrations)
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
        fakeReaper.missingFunctions.insert(name);
        EXPECT_EQ(LoadFakePlugin(), 1); // idle
        EXPECT_TRUE(fakeReaper.registrations.empty());
        UnloadFakePlugin();
        if (name == "ShowConsoleMsg") // which reports the others, so nothing can report it
        {
            continue;
        }
        EXPECT_NE(fakeReaper.console.find("\"" + name + "\""), std::string::npos) << fakeReaper.console;
    }
}

TEST(PluginEntryTest, LoadsWithoutAFunctionThatThePluginDoesNotUse)
{
    ResetFakeReaper();
    ASSERT_FALSE(GetFakeFunction("TrackFX_GetCount"));
    EXPECT_EQ(LoadFakePlugin(), 1);
    UnloadFakePlugin();
}

TEST(PluginEntryTest, StaysIdleInAnIncompatibleHost)
{
    ResetFakeReaper();
    reaper_plugin_info_t info = {REAPER_PLUGIN_VERSION + 1, nullptr, nullptr, GetFakeFunction};
    EXPECT_EQ(REAPER_PLUGIN_ENTRYPOINT(nullptr, &info), 1);
    EXPECT_TRUE(fakeReaper.registrations.empty());
}

TEST(PluginEntryTest, SecondCopyOfThePluginStaysIdle)
{
    for (const char* taken : {"AK5K_REASOLOTUS", "AK5K_REASOLOTUS_INIT"})
    {
        SCOPED_TRACE(taken);
        ResetFakeReaper();
        custom_action_register_t other = {0, taken, "ReaSolotus", nullptr};
        fakeReaper.registrations.push_back({"custom_action", &other, 1});
        EXPECT_EQ(LoadFakePlugin(), 1); // REAPER would crash when it quits after a 0
        EXPECT_EQ(fakeReaper.registrations.size(), 1u);
        EXPECT_NE(fakeReaper.console.find("already loaded"), std::string::npos) << fakeReaper.console;
        UnloadFakePlugin();
        EXPECT_EQ(fakeReaper.registrations.size(), 1u);
    }
}
