// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/filesystem_attributes.h"
#include "utils/testing_framework.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <unistd.h>

#ifdef __linux__
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#endif

namespace fs = std::filesystem;

namespace {
bool mountAllowsExecution(const fs::path& path) {
    struct statvfs stats {};
    EXPECT_EQ(::statvfs(path.c_str(), &stats), 0);
    return (stats.f_flag & ST_NOEXEC) == 0;
}
}

class FilesystemAttributesTest : public TempDirTest {
protected:
    fs::path testFile;
    
    void SetUp() override {
        TempDirTest::SetUp();
        testFile = testDir / "testfile.txt";
        std::ofstream(testFile) << "content";
    }
};

using EmbeddedNulTest = TempDirTest;

TEST_F(EmbeddedNulTest, RejectsAttributeQueriesAndPermissionChanges) {
    const fs::path file = testDir / "real.txt";
    std::ofstream(file) << "content";
    fs::permissions(file, fs::perms::owner_read);
    const fs::path path = file.native() + '\0' + "x";
    const auto invalid = std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));

    EXPECT_EQ(utils::exists(path), invalid);
    EXPECT_EQ(utils::isFile(path), invalid);
    EXPECT_EQ(utils::isDirectory(path), invalid);
    EXPECT_EQ(utils::isSymlink(path), invalid);
    EXPECT_EQ(utils::getFileSize(path), invalid);
    EXPECT_EQ(utils::getPermissions(path), invalid);
    EXPECT_EQ(utils::setPermissions(path, fs::perms::owner_all), invalid);
    EXPECT_EQ(utils::addPermissions(path, fs::perms::owner_write), invalid);
    EXPECT_EQ(utils::removePermissions(path, fs::perms::owner_read), invalid);
    EXPECT_EQ(fs::status(file).permissions(), fs::perms::owner_read);
}

TEST_F(FilesystemAttributesTest, NothingLiesBelowAFile) {
    const fs::path below = testFile / "child";
    EXPECT_EQ(utils::exists(below), false);
    EXPECT_EQ(utils::isFile(below), false);
    EXPECT_EQ(utils::isDirectory(below), false);
    EXPECT_EQ(utils::isSymlink(below), false);
}

TEST_F(FilesystemAttributesTest, GetAndSetPermissions) {
    auto initialPermsResult = utils::getPermissions(testFile);
    ASSERT_TRUE(initialPermsResult.has_value());
    
    auto newPerms = fs::perms::owner_read | fs::perms::owner_write;
    auto setResult = utils::setPermissions(testFile, newPerms);
    ASSERT_TRUE(setResult.has_value());

    auto finalPermsResult = utils::getPermissions(testFile);
    ASSERT_TRUE(finalPermsResult.has_value());
    EXPECT_EQ(finalPermsResult.value(), newPerms);

    auto nonExistentPath = testDir / "nonexistent.txt";
    auto getNonExistentResult = utils::getPermissions(nonExistentPath);
    EXPECT_FALSE(getNonExistentResult.has_value());
    EXPECT_EQ(utils::setPermissions(nonExistentPath, newPerms),
              std::unexpected(std::errc::no_such_file_or_directory));
}

TEST_F(FilesystemAttributesTest, AddAndRemovePermissions) {
    auto initialPerms = fs::perms::owner_read | fs::perms::owner_write;
    ASSERT_TRUE(utils::setPermissions(testFile, initialPerms).has_value());

    auto addPerms = fs::perms::owner_exec;
    auto addResult = utils::addPermissions(testFile, addPerms);
    ASSERT_TRUE(addResult.has_value());

    auto permsAfterAdd = utils::getPermissions(testFile);
    ASSERT_TRUE(permsAfterAdd.has_value());
    EXPECT_EQ(permsAfterAdd.value(), initialPerms | addPerms);

    auto removePerms = fs::perms::owner_write;
    auto removeResult = utils::removePermissions(testFile, removePerms);
    ASSERT_TRUE(removeResult.has_value());

    auto permsAfterRemove = utils::getPermissions(testFile);
    ASSERT_TRUE(permsAfterRemove.has_value());
    EXPECT_EQ(permsAfterRemove.value(), fs::perms::owner_read | fs::perms::owner_exec);
}

TEST_F(FilesystemAttributesTest, ReadWriteExecutableChecks) {
    EXPECT_TRUE(utils::isReadable(testFile).value());
    EXPECT_TRUE(utils::isWritable(testFile).value());
    
    #ifndef _WIN32
    EXPECT_FALSE(utils::isExecutable(testFile).value());
    #endif

    ASSERT_TRUE(utils::setPermissions(testFile, fs::perms::owner_read).has_value());
    EXPECT_TRUE(utils::isReadable(testFile).value());
    if (::geteuid() != 0) {
        EXPECT_FALSE(utils::isWritable(testFile).value());
    }

    #ifndef _WIN32
    EXPECT_FALSE(utils::isExecutable(testFile).value());
    ASSERT_TRUE(utils::addPermissions(testFile, fs::perms::owner_exec).has_value());
    EXPECT_EQ(utils::isExecutable(testFile).value(), mountAllowsExecution(testFile));
    #endif
}

#ifdef __linux__
TEST_F(FilesystemAttributesTest, Chown) {
    for (const auto* owner : {"nonexistentuser_12345", ""}) {
        auto result = utils::chown(testFile, owner, "nonexistentgroup_12345");
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    }

    if (getuid() != 0) {
        auto nonRootResult = utils::chown(testFile, "root", "");
        EXPECT_FALSE(nonRootResult.has_value());
    }
}

TEST_F(FilesystemAttributesTest, ChownRejectsEmbeddedNul) {
    const fs::path nulPath(std::string("bad\0path", 8));
    auto pathRes = utils::chown(nulPath, "", "");
    ASSERT_FALSE(pathRes.has_value());
    EXPECT_EQ(pathRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    const std::string nulOwner("root\0extra", 10);
    auto ownerRes = utils::chown(testFile, nulOwner, "");
    ASSERT_FALSE(ownerRes.has_value());
    EXPECT_EQ(ownerRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    const std::string nulGroup("root\0extra", 10);
    auto groupRes = utils::chown(testFile, "", nulGroup);
    ASSERT_FALSE(groupRes.has_value());
    EXPECT_EQ(groupRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST_F(FilesystemAttributesTest, ChownCurrentOwnerAndGroupSucceeds) {
    const struct passwd* pw = ::getpwuid(::geteuid());
    const struct group* gr = ::getgrgid(::getegid());
    if (pw == nullptr || gr == nullptr) {
        GTEST_SKIP() << "Current UID or GID has no name database entry.";
    }

    auto result = utils::chown(testFile, pw->pw_name, gr->gr_name);
    EXPECT_TRUE(result.has_value());
}

TEST_F(FilesystemAttributesTest, ChownChangesGroup) {
    const int count = ::getgroups(0, nullptr);
    ASSERT_GE(count, 0);
    std::vector<gid_t> groups(static_cast<size_t>(count));
    ASSERT_EQ(::getgroups(count, groups.data()), count);
    groups.push_back(::getegid());

    struct stat info {};
    ASSERT_EQ(::stat(testFile.c_str(), &info), 0);
    for (const auto gid : groups) {
        if (gid == info.st_gid) continue;
        const auto* group = ::getgrgid(gid);
        if (group == nullptr) continue;

        const auto result = utils::chown(testFile, "", group->gr_name);
        // A user namespace can list groups that the kernel won't let us assign.
        if (!result && ::chown(testFile.c_str(), -1, gid) != 0) continue;
        ASSERT_TRUE(result.has_value()) << result.error().message();
        ASSERT_EQ(::stat(testFile.c_str(), &info), 0);
        EXPECT_EQ(info.st_gid, gid);
        return;
    }
    GTEST_SKIP() << "No other named group can be assigned to the test file";
}
#endif

TEST_F(FilesystemAttributesTest, ExistsIsFileIsDirectory) {
    auto dirPath = testDir / "subdir";
    fs::create_directory(dirPath);

    auto existsFile = utils::exists(testFile);
    ASSERT_TRUE(existsFile.has_value());
    EXPECT_TRUE(existsFile.value());

    auto isFileResult = utils::isFile(testFile);
    ASSERT_TRUE(isFileResult.has_value());
    EXPECT_TRUE(isFileResult.value());

    auto isDirResult = utils::isDirectory(testFile);
    ASSERT_TRUE(isDirResult.has_value());
    EXPECT_FALSE(isDirResult.value());
    
    auto isDirResult2 = utils::isDirectory(dirPath);
    ASSERT_TRUE(isDirResult2.has_value());
    EXPECT_TRUE(isDirResult2.value());
}

TEST_F(FilesystemAttributesTest, ExistsErrorPropagation) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    fs::path inaccessibleDir = testDir / "inaccessible";
    fs::create_directory(inaccessibleDir);
    fs::path childFile = inaccessibleDir / "child.txt";
    std::ofstream(childFile) << "content";

    const ScopedPermissionsGuard guard(inaccessibleDir, fs::perms::none);

    auto existsResult = utils::exists(childFile);
    ASSERT_FALSE(existsResult.has_value());
}

TEST_F(FilesystemAttributesTest, GetFileSize) {
    auto path = testDir / "size.txt";
    std::string content = "12345";
    std::ofstream(path) << content;
    
    auto result = utils::getFileSize(path);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), content.size());

    auto emptyPath = testDir / "empty.txt";
    std::ofstream(emptyPath) << "";
    result = utils::getFileSize(emptyPath);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), 0);

    result = utils::getFileSize(testDir / "nonexistent");
    ASSERT_FALSE(result.has_value());

    result = utils::getFileSize(testDir);
    ASSERT_FALSE(result.has_value());
}

TEST_F(FilesystemAttributesTest, IsSymlink) {
    auto targetPath = testDir / "target.txt";
    std::ofstream(targetPath) << "symlink target";
    auto linkPath = testDir / "link.txt";

    std::error_code ec;
    fs::create_symlink(targetPath, linkPath, ec);
    if (ec) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    auto isSymlinkResult = utils::isSymlink(linkPath);
    ASSERT_TRUE(isSymlinkResult.has_value());
    EXPECT_TRUE(isSymlinkResult.value());
    
    auto isNotSymlinkResult = utils::isSymlink(targetPath);
    ASSERT_TRUE(isNotSymlinkResult.has_value());
    EXPECT_FALSE(isNotSymlinkResult.value());
}

// What the calling user may do is asked for all three functions at once: read, write, execute.
class AccessCheckTest : public TempDirTest {
protected:
    using Access = std::array<utils::Result<bool>, 3>;

    static Access access(const fs::path& path) {
        return {utils::isReadable(path), utils::isWritable(path), utils::isExecutable(path)};
    }

    static Access allFail(std::error_code ec) {
        return {std::unexpected(ec), std::unexpected(ec), std::unexpected(ec)};
    }
};

TEST_F(AccessCheckTest, ModeBitsOfOthersDoNotCount) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root may do everything";
    const fs::path file = testDir / "file";
    std::ofstream(file) << "data";

    ASSERT_TRUE(utils::setPermissions(file, fs::perms::none).has_value());
    EXPECT_EQ(access(file), (Access{false, false, false}));
    ASSERT_TRUE(utils::setPermissions(file, fs::perms::group_all | fs::perms::others_all).has_value());
    EXPECT_EQ(access(file), (Access{false, false, false}));
    ASSERT_TRUE(utils::setPermissions(file, fs::perms::owner_read | fs::perms::owner_exec).has_value());
    EXPECT_EQ(access(file), (Access{true, false, mountAllowsExecution(file)}));
}

TEST_F(AccessCheckTest, FolderAccess) {
    const fs::path folder = testDir / "folder";
    ASSERT_TRUE(fs::create_directory(folder));
    EXPECT_EQ(access(folder), (Access{true, true, true}));

    if (::geteuid() == 0) GTEST_SKIP() << "Root may do everything";
    ASSERT_TRUE(utils::setPermissions(folder, fs::perms::owner_read).has_value());
    EXPECT_EQ(access(folder), (Access{true, false, false}));
}

TEST_F(AccessCheckTest, PathThatCannotBeCheckedIsAnError) {
    EXPECT_EQ(access(testDir / "missing"), allFail(std::make_error_code(std::errc::no_such_file_or_directory)));
    EXPECT_EQ(access(fs::path(std::string("bad\0path", 8))),
              allFail(utils::make_error_code(utils::UtilsError::invalidArgument)));
}
