#include "testing/fake_reaper.h"

#include <gtest/gtest.h>

static int CountRegistrations(const char* type)
{
    int count = 0;
    for (const FakeRegistration& registration : fakeReaper.registrations)
        if (registration.type == type)
            count++;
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
        ADD_FAILURE() << registration.type << " is still registered.";
}

TEST(PluginEntryTest, LoadNamesTheFunctionThatReaperLacks)
{
    for (const std::string& name : GetFakeFunctionNames())
    {
        SCOPED_TRACE(name);
        ResetFakeReaper();
        fakeReaper.missingFunctions.insert(name);
        EXPECT_EQ(LoadFakePlugin(), 0);
        EXPECT_TRUE(fakeReaper.registrations.empty());
        // ShowConsoleMsg reports the others, so nothing can report it.
        std::string reportedName = name == "ShowConsoleMsg" ? "" : "\"" + name + "\"";
        EXPECT_NE(fakeReaper.console.find(reportedName), std::string::npos) << fakeReaper.console;
        UnloadFakePlugin();
    }
}

TEST(PluginEntryTest, LoadsWithoutAFunctionThatThePluginDoesNotUse)
{
    ResetFakeReaper();
    ASSERT_FALSE(GetFakeFunction("TrackFX_GetCount"));
    EXPECT_EQ(LoadFakePlugin(), 1);
    UnloadFakePlugin();
}

TEST(PluginEntryTest, LoadFailsInAnIncompatibleHost)
{
    ResetFakeReaper();
    reaper_plugin_info_t info = {REAPER_PLUGIN_VERSION + 1, nullptr, nullptr, GetFakeFunction};
    EXPECT_EQ(REAPER_PLUGIN_ENTRYPOINT(nullptr, &info), 0);
    EXPECT_TRUE(fakeReaper.registrations.empty());
}
