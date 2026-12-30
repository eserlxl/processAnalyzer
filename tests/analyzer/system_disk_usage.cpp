// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"

#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/statvfs.h>
#include <vector>

using namespace process_analyzer;

// The library calls this function, because both are compiled with _FILE_OFFSET_BITS=64.
extern "C" int statvfs(const char* file, struct statvfs* buf) noexcept {
    if (std::string_view(file) != "/mock-fragments") {
        const utils::ScopedFd fd(::open(file, O_PATH | O_CLOEXEC));
        return fd.get() < 0 ? -1 : ::fstatvfs(fd.get(), buf);
    }
    constexpr unsigned long blockSize = 65536;
    constexpr unsigned long fragmentSize = 4096;
    *buf = {};
    buf->f_bsize = blockSize;
    buf->f_frsize = fragmentSize;
    buf->f_blocks = 4;
    buf->f_bfree = 2;
    buf->f_bavail = 1;
    return 0;
}

class GetSystemDiskUsageTest : public ::testing::Test {
protected:
    MockProc mockProc{"mock_proc_diskusage_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
};

TEST_F(GetSystemDiskUsageTest, ParsesRealMountPoint) {
    // Use mockProc.getPath() as the mount point — it's a real directory statvfs can query.
    std::string mountPoint = mockProc.getPath();
    std::string mountsContent =
        "/dev/sda1 " + mountPoint + " ext4 rw,relatime 0 0\n";
    mockProc.createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_FALSE(mounts.empty());
    const MountPointInfo& mp = mounts[0];
    EXPECT_EQ(mp.mountSource, "/dev/sda1");
    EXPECT_EQ(mp.mountPoint, mountPoint);
    EXPECT_EQ(mp.filesystemType, "ext4");
    struct statvfs stats{};
    ASSERT_EQ(::statvfs(mountPoint.c_str(), &stats), 0);
    EXPECT_EQ(mp.totalSpaceBytes, static_cast<unsigned long long>(stats.f_blocks) * stats.f_frsize);
}

TEST_F(GetSystemDiskUsageTest, AvailableSpaceExcludesReservedBlocks) {
    mockProc.createFileAt("mounts", "/dev/sda1 / ext4 rw,relatime 0 0\n");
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
    const auto root = mockProc.getPath();
    std::string mountsContent = "/dev/sda1 " + root + " ext4 rw 0 0\n";
    for (const auto* type : {
             "proc", "sysfs", "devtmpfs", "cgroup", "cgroup2", "tmpfs", "devpts",
             "hugetlbfs", "mqueue", "debugfs", "tracefs", "securityfs", "pstore",
             "bpf", "autofs", "fusectl", "efivarfs", "configfs", "binfmt_misc", "squashfs", "ramfs",
         }) {
        mockProc.createDirectoryAt(type);
        mountsContent += "/dev/loop0 " + root + "/" + type + " " + type + " ro 0 0\n";
    }
    mockProc.createFileAt("mounts", mountsContent);

    const auto mounts = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(mounts.has_value());
    std::vector<std::string> types;
    for (const auto& mount : *mounts) types.push_back(mount.filesystemType);
    EXPECT_EQ(types, std::vector<std::string>{"ext4"});
}

TEST_F(GetSystemDiskUsageTest, SkipsMountsWithoutCapacity) {
    const auto mountPoint = mockProc.getPath();
    mockProc.createFileAt("mounts",
        "/dev/sda1 /proc ext4 rw 0 0\n"
        "/dev/sda2 " + mountPoint + " ext4 rw 0 0\n");

    const auto mounts = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(mounts.has_value());
    ASSERT_EQ(mounts->size(), 1U);
    EXPECT_EQ(mounts->front().mountPoint, mountPoint);
}

TEST_F(GetSystemDiskUsageTest, SkipsNonExistentMountPoints) {
    const auto root = mockProc.getPath();
    mockProc.createFileAt("mounts", "/dev/sda99 " + root + "/missing ext4 rw 0 0\n/dev/sda1 " + root + " ext4 rw 0 0\n");

    const auto mounts = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(mounts.has_value());
    ASSERT_EQ(mounts->size(), 1U);
    EXPECT_EQ(mounts->front().mountPoint, root);
}

TEST_F(GetSystemDiskUsageTest, ListsMountPathWithSpace) {
    mockProc.createDirectoryAt("my disk101");
    mockProc.createDirectoryAt("other\tdir\n\\");
    const std::string plainPath = mockProc.getPath();
    const std::string realPath = plainPath + "/my disk101";
    const std::string escapedPath = plainPath + "/my\\040disk101";
    const std::string specialRealPath = plainPath + "/other\tdir\n\\";
    const std::string specialEscapedPath = plainPath + R"(/other\011dir\012\134)";
    std::string mountsContent =
        "/dev/sda1 " + plainPath + " ext4 rw,relatime 0 0\n"
        "label\\043disk\\0401 " + escapedPath + " ext4 rw,relatime 0 0\n"
        "/dev/sd\\134040\\0111\\012x " + specialEscapedPath + " ext4 rw,relatime 0 0\n";
    mockProc.createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 3U);
    EXPECT_EQ(mounts[0].mountSource, "/dev/sda1");
    EXPECT_EQ(mounts[0].mountPoint, plainPath);
    EXPECT_EQ(mounts[1].mountSource, "label#disk 1");
    EXPECT_EQ(mounts[1].mountPoint, realPath);
    EXPECT_GT(mounts[1].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[2].mountSource, "/dev/sd\\040\t1\nx");
    EXPECT_EQ(mounts[2].mountPoint, specialRealPath);
    EXPECT_GT(mounts[2].totalSpaceBytes, 0ULL);
}

TEST_F(GetSystemDiskUsageTest, ListsOverlayWithCapacity) {
    const std::string overlayPath = mockProc.getPath();
    for (const auto* dir : {"ntfs", "sshfs", "fuse", "doc", "gvfs", "nfs"}) mockProc.createDirectoryAt(dir);
    std::string mountsContent =
        "overlay " + overlayPath + " overlay rw,relatime 0 0\n"
        "/dev/sdb1 " + overlayPath + "/ntfs fuseblk rw,nosuid,nodev 0 0\n"
        "user@host:/srv " + overlayPath + "/sshfs fuse.sshfs rw,nosuid,nodev 0 0\n"
        "custom " + overlayPath + "/fuse fuse rw 0 0\n"
        "portal " + overlayPath + "/doc fuse.portal rw 0 0\n"
        "gvfsd-fuse " + overlayPath + "/gvfs fuse.gvfsd-fuse rw 0 0\n"
        "server:/data " + overlayPath + "/nfs nfs rw 0 0\n"
        "server:/home /mock-fragments nfs4 rw 0 0\n";
    mockProc.createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 8U);
    EXPECT_EQ(mounts[0].mountSource, "overlay");
    EXPECT_EQ(mounts[0].mountPoint, overlayPath);
    EXPECT_EQ(mounts[0].filesystemType, "overlay");
    EXPECT_EQ(mounts[1].filesystemType, "fuseblk");
    EXPECT_EQ(mounts[2].filesystemType, "fuse.sshfs");
    EXPECT_EQ(mounts[3].filesystemType, "fuse");
    EXPECT_EQ(mounts[4].filesystemType, "fuse.portal");
    EXPECT_EQ(mounts[5].filesystemType, "fuse.gvfsd-fuse");
    EXPECT_EQ(mounts[6].filesystemType, "nfs");
    EXPECT_EQ(mounts[6].mountSource, "server:/data");
    EXPECT_EQ(mounts[6].mountPoint, overlayPath + "/nfs");
    EXPECT_EQ(mounts[7].filesystemType, "nfs4");
    EXPECT_EQ(mounts[7].mountSource, "server:/home");
    EXPECT_EQ(mounts[7].mountPoint, "/mock-fragments");
    EXPECT_EQ(mounts[7].totalSpaceBytes, 16384ULL);
    EXPECT_EQ(mounts[7].freeSpaceBytes, 8192ULL);
    EXPECT_EQ(mounts[7].availableSpaceBytes, 4096ULL);
    for (const auto& mount : mounts) EXPECT_GT(mount.totalSpaceBytes, 0ULL) << mount.filesystemType;
}

TEST_F(GetSystemDiskUsageTest, KeepsLastMountAtOnePath) {
    const std::string overmountedPath = mockProc.getPath();
    mockProc.createDirectoryAt("hidden_by_tmpfs");
    mockProc.createDirectoryAt("automounted");
    const std::string hiddenPath = overmountedPath + "/hidden_by_tmpfs";
    const std::string autoPath = overmountedPath + "/automounted";
    std::string mountsContent =
        "/dev/sda1 " + overmountedPath + " ext4 rw,relatime 0 0\n"
        "/dev/sdb1 " + overmountedPath + " xfs rw,relatime 0 0\n"
        "/dev/sdc1 " + hiddenPath + " ext4 rw,relatime 0 0\n"
        "tmpfs " + hiddenPath + " tmpfs rw,nosuid,nodev 0 0\n"
        "systemd-1 " + autoPath + " autofs rw,relatime 0 0\n"
        "/dev/sdd1 " + autoPath + " ext4 rw,relatime 0 0\n";
    mockProc.createFileAt("mounts", mountsContent);

    auto result = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(result.has_value());
    const auto& mounts = result.value();
    ASSERT_EQ(mounts.size(), 2U);
    EXPECT_EQ(mounts[0].mountSource, "/dev/sdb1");
    EXPECT_EQ(mounts[0].mountPoint, overmountedPath);
    EXPECT_EQ(mounts[0].filesystemType, "xfs");
    EXPECT_GT(mounts[0].totalSpaceBytes, 0ULL);
    EXPECT_EQ(mounts[1].mountSource, "/dev/sdd1");
    EXPECT_EQ(mounts[1].mountPoint, autoPath);
    EXPECT_EQ(mounts[1].filesystemType, "ext4");
    EXPECT_GT(mounts[1].totalSpaceBytes, 0ULL);
}

TEST_F(GetSystemDiskUsageTest, UnnamedTmpfsHidesOlderMountAndCarriageReturnStaysInPath) {
    const auto root = mockProc.getPath();
    mockProc.createDirectoryAt("disk\rname");
    const auto path = root + "/disk\rname";
    mockProc.createFileAt("mounts",
        "/dev/sda1 " + root + " ext4 rw 0 0\n"
        " " + root + " tmpfs rw 0 0\n"
        " " + path + " fuse.my\\040type rw 0 0\n"
        "cut " + path + " tmpfs");

    const auto mounts = analyzer.getSystemDiskUsage();
    ASSERT_TRUE(mounts.has_value());
    ASSERT_EQ(mounts->size(), 1U);
    EXPECT_TRUE(mounts->front().mountSource.empty());
    EXPECT_EQ(mounts->front().mountPoint, path);
    EXPECT_EQ(mounts->front().filesystemType, "fuse.my type");
}

TEST_F(GetSystemDiskUsageTest, MissingMountsReturnsError) {
    auto result = analyzer.getSystemDiskUsage();
    EXPECT_FALSE(result.has_value());
}
