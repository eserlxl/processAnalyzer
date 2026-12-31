// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/testing_framework.h"

#include <filesystem>
#include <memory>
#include <string>

using namespace process_analyzer;

class GetProcessCgroupInfoTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_cgroup_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr int kPid = 8200;
    static constexpr int kAbsentPid = 9999;

    void SetUp() override {
        mockProc->buildProcess(kPid).withName("cgroupproc").withParent(1).create();
    }
};

TEST_F(GetProcessCgroupInfoTest, ParsesCgroupEntries) {
    mockProc->createFileAt(std::to_string(kPid) + "/cgroup",
        "12:cpu,cpuacct:/docker/abc\n"
        "1:name=systemd:/\n"
        "0::/user.slice/app.slice/dbus-:1.2-org.example@0.service\n");

    auto result = analyzer.getProcessCgroupInfo(kPid);
    ASSERT_TRUE(result.has_value());
    const CgroupInfo& info = result.value();
    ASSERT_EQ(info.entries.size(), 3U);

    EXPECT_EQ(info.entries[0].id, 12);
    EXPECT_EQ(info.entries[0].controllers, "cpu,cpuacct");
    EXPECT_EQ(info.entries[0].path, "/docker/abc");

    EXPECT_EQ(info.entries[1].id, 1);
    EXPECT_EQ(info.entries[1].controllers, "name=systemd");
    EXPECT_EQ(info.entries[1].path, "/");

    EXPECT_EQ(info.entries[2].id, 0);
    EXPECT_EQ(info.entries[2].controllers, "");
    EXPECT_EQ(info.entries[2].path, "/user.slice/app.slice/dbus-:1.2-org.example@0.service");
}

TEST_F(GetProcessCgroupInfoTest, AbsentPidReturnsError) {
    auto result = analyzer.getProcessCgroupInfo(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetProcessCgroupInfoTest, MissingCgroupFileReturnsError) {
    // Process dir exists but no cgroup file
    auto result = analyzer.getProcessCgroupInfo(kPid);
    EXPECT_FALSE(result.has_value());
}
