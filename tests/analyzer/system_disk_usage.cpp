// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/testing_framework.h"

#include <filesystem>
#include <memory>
#include <string>
#include <sys/statvfs.h>

class GetSystemDiskUsageTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    GetSystemDiskUsageTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_diskusage_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(GetSystemDiskUsageTest, ParsesRealMountPoint) {
    // Use mockProc->getPath() as the mount point — it's a real directory statvfs can query.
    std::string mountPoint = mockProc->getPath();
    std::string mountsContent =
        "/dev/sda1 " + mountPoint + " ext4 rw,relatime 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_FALSE(mounts.empty());
    const MountPointInfo& mp = mounts[0];
    EXPECT_EQ(mp.device, "/dev/sda1");
    EXPECT_EQ(mp.mountPoint, mountPoint);
    EXPECT_EQ(mp.filesystemType, "ext4");
    struct statvfs stats{};
    ASSERT_EQ(::statvfs(mountPoint.c_str(), &stats), 0);
    EXPECT_EQ(mp.totalSpaceBytes, static_cast<unsigned long long>(stats.f_blocks) * stats.f_frsize);
}

TEST_F(GetSystemDiskUsageTest, AvailableSpaceExcludesReservedBlocks) {
    mockProc->createFileAt("mounts", "/dev/sda1 / ext4 rw,relatime 0 0\n");
    const auto reservedBytes = [] {
        struct statvfs stats{};
        EXPECT_EQ(::statvfs("/", &stats), 0);
        return static_cast<unsigned long long>(stats.f_bfree - stats.f_bavail) * stats.f_frsize;
    };
    const auto reserved = reservedBytes();
    const auto mounts = analyzer.getSystemDiskUsage();
    // Other programs write all the time, but most filesystems hold a fixed share back for root.
    if (reserved == 0 || reservedBytes() != reserved) GTEST_SKIP() << "No fixed reserve on the root filesystem";

    ASSERT_TRUE(mounts);
    ASSERT_EQ(mounts->size(), 1U);
    EXPECT_EQ(mounts->front().freeSpaceBytes - mounts->front().availableSpaceBytes, reserved);
}

TEST_F(GetSystemDiskUsageTest, SkipsPseudoFilesystems) {
    std::string mountPoint = mockProc->getPath();
    std::string mountsContent =
        "proc /proc proc rw 0 0\n"
        "sysfs /sys sysfs rw 0 0\n"
        "tmpfs /run tmpfs rw 0 0\n"
        "nsfs /proc/self nsfs rw 0 0\n" // of a type without a rule: left out because it has no blocks
        "/dev/sda1 " + mountPoint + " ext4 rw,relatime 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 1U);
    EXPECT_EQ(mounts[0].filesystemType, "ext4");
}

TEST_F(GetSystemDiskUsageTest, SkipsBinfmtMiscAndFuseEntries) {
    std::string mountPoint = mockProc->getPath();
    mockProc->createDirectoryAt("binfmt_misc");
    std::string mountsContent =
        "binfmt_misc " + mountPoint + "/binfmt_misc binfmt_misc rw 0 0\n"
        "portal " + mountPoint + "/doc fuse.portal rw 0 0\n"
        "gvfsd-fuse " + mountPoint + "/gvfs fuse.gvfsd-fuse rw 0 0\n"
        "overlay " + mountPoint + "/overlay overlay rw 0 0\n"
        "/dev/sda1 " + mountPoint + " ext4 rw,relatime 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    // Only the ext4 entry (with real statvfs-queryable mount point) should survive.
    ASSERT_EQ(mounts.size(), 1U);
    EXPECT_EQ(mounts[0].filesystemType, "ext4");
}

TEST_F(GetSystemDiskUsageTest, SkipsNonExistentMountPoints) {
    // A mount entry whose mount point does not exist on this system will cause
    // statvfs() to fail, so getSystemDiskUsage() silently skips it.
    std::string mountsContent =
        "/dev/sda99 /nonexistent/mount/point ext4 rw 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(GetSystemDiskUsageTest, ListsMountPathWithSpace) {
    mockProc->createDirectoryAt("my disk101");
    mockProc->createDirectoryAt("other\tdir\n\\");
    const std::string plainPath = mockProc->getPath();
    const std::string realPath = plainPath + "/my disk101";
    const std::string escapedPath = plainPath + "/my\\040disk101";
    const std::string specialRealPath = plainPath + "/other\tdir\n\\";
    const std::string specialEscapedPath = plainPath + R"(/other\011dir\012\134)";
    std::string mountsContent =
        "/dev/sda1 " + plainPath + " ext4 rw,relatime 0 0\n"
        "label\\043disk\\0401 " + escapedPath + " ext4 rw,relatime 0 0\n"
        "/dev/sd\\134040\\0111\\012x " + specialEscapedPath + " ext4 rw,relatime 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 3U);
    EXPECT_EQ(mounts[0].device, "/dev/sda1");
    EXPECT_EQ(mounts[0].mountPoint, plainPath);
    EXPECT_EQ(mounts[1].device, "label#disk 1");
    EXPECT_EQ(mounts[1].mountPoint, realPath);
    EXPECT_GT(mounts[1].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[2].device, "/dev/sd\\040\t1\nx");
    EXPECT_EQ(mounts[2].mountPoint, specialRealPath);
    EXPECT_GT(mounts[2].totalSpaceBytes, 0ULL);
}

TEST_F(GetSystemDiskUsageTest, ListsOverlayWithCapacity) {
    const std::string overlayPath = mockProc->getPath();
    mockProc->createDirectoryAt("ntfs");
    mockProc->createDirectoryAt("sshfs");
    mockProc->createDirectoryAt("fuse");
    const std::string ntfsPath = overlayPath + "/ntfs";
    const std::string sshfsPath = overlayPath + "/sshfs";
    const std::string fusePath = overlayPath + "/fuse";
    std::string mountsContent =
        "overlay " + overlayPath + " overlay rw,relatime 0 0\n"
        "/dev/sdb1 " + ntfsPath + " fuseblk rw,nosuid,nodev 0 0\n"
        "user@host:/srv " + sshfsPath + " fuse.sshfs rw,nosuid,nodev 0 0\n"
        "custom " + fusePath + " fuse rw 0 0\n"
        "portal /nonexistent/fuse/portal fuse.portal rw 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 4U);
    EXPECT_EQ(mounts[0].device, "overlay");
    EXPECT_EQ(mounts[0].mountPoint, overlayPath);
    EXPECT_EQ(mounts[0].filesystemType, "overlay");
    EXPECT_GT(mounts[0].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[1].filesystemType, "fuseblk");
    EXPECT_GT(mounts[1].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[2].filesystemType, "fuse.sshfs");
    EXPECT_GT(mounts[2].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[3].filesystemType, "fuse");
    EXPECT_GT(mounts[3].totalSpaceBytes, 0ULL);
}

TEST_F(GetSystemDiskUsageTest, KeepsLastMountAtOnePath) {
    const std::string overmountedPath = mockProc->getPath();
    mockProc->createDirectoryAt("hidden_by_tmpfs");
    mockProc->createDirectoryAt("automounted");
    const std::string hiddenPath = overmountedPath + "/hidden_by_tmpfs";
    const std::string autoPath = overmountedPath + "/automounted";
    std::string mountsContent =
        "/dev/sda1 " + overmountedPath + " ext4 rw,relatime 0 0\n"
        "/dev/sdb1 " + overmountedPath + " xfs rw,relatime 0 0\n"
        "/dev/sdc1 " + hiddenPath + " ext4 rw,relatime 0 0\n"
        "tmpfs " + hiddenPath + " tmpfs rw,nosuid,nodev 0 0\n"
        "systemd-1 " + autoPath + " autofs rw,relatime 0 0\n"
        "/dev/sdd1 " + autoPath + " ext4 rw,relatime 0 0\n";
    mockProc->createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 2U);
    EXPECT_EQ(mounts[0].device, "/dev/sdb1");
    EXPECT_EQ(mounts[0].mountPoint, overmountedPath);
    EXPECT_EQ(mounts[0].filesystemType, "xfs");
    EXPECT_GT(mounts[0].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[1].device, "/dev/sdd1");
    EXPECT_EQ(mounts[1].mountPoint, autoPath);
    EXPECT_EQ(mounts[1].filesystemType, "ext4");
    EXPECT_GT(mounts[1].totalSpaceBytes, 0ULL);
}

TEST_F(GetSystemDiskUsageTest, UnnamedTmpfsHidesOlderMountAndCarriageReturnStaysInPath) {
    const auto root = mockProc->getPath();
    mockProc->createDirectoryAt("disk\rname");
    const auto path = root + "/disk\rname";
    mockProc->createFileAt("mounts",
        "/dev/sda1 " + root + " ext4 rw 0 0\n"
        " " + root + " tmpfs rw 0 0\n"
        " " + path + " fuse.my\\040type rw 0 0\n"
        "cut " + path + " tmpfs");

    const auto mounts = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(mounts.has_value());
    ASSERT_EQ(mounts->size(), 1U);
    EXPECT_TRUE(mounts->front().device.empty());
    EXPECT_EQ(mounts->front().mountPoint, path);
    EXPECT_EQ(mounts->front().filesystemType, "fuse.my type");
}

TEST_F(GetSystemDiskUsageTest, MissingMountsReturnsError) {
    auto result = analyzer.getSystemDiskUsage();
    EXPECT_FALSE(result.has_value());
}
