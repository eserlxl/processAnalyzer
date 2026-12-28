// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/filesystem_operations.h"
#include "utils/file.h" // For readTextFile
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"
#include <algorithm>
#include <array>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr size_t crossFsPayloadSize = 16384;
constexpr size_t crossFsByteModulus = 257; // All bytes occur, and each block has another text.
constexpr mode_t customFileMode = 0750;
constexpr mode_t modeMask = 07777;
constexpr mode_t expectedTempFileMode = 0600;
constexpr mode_t expectedTempDirMode = 0700;
constexpr mode_t testUmask = 0022;
constexpr time_t fixedMtimeSec = 1700000000;
constexpr size_t fsizeLimitBytes = 4096;
constexpr size_t truncatedMovePayloadSize = 8192;
constexpr std::array destinationOperations{
    std::pair{"copy", utils::copyFile},
    std::pair{"move", utils::moveFile},
    std::pair{"link", utils::createSymlink},
};
constexpr std::array invalidDestinationNames{"", ".", ".."};

fs::path tryCreateDirOnDifferentDevice(const fs::path& baseDir, dev_t excludedDev) {
    struct stat baseStat {};
    if (::stat(baseDir.c_str(), &baseStat) != 0 || baseStat.st_dev == excludedDev) {
        return {};
    }
    std::string tmpl = (baseDir / "pa_cross_fs_XXXXXX").string();
    char* created = ::mkdtemp(tmpl.data());
    if (created == nullptr) {
        return {};
    }
    fs::path createdPath(created);
    struct stat createdStat {};
    if (::stat(createdPath.c_str(), &createdStat) != 0 || createdStat.st_dev == excludedDev) {
        std::error_code ec;
        fs::remove_all(createdPath, ec);
        return {};
    }
    return createdPath;
}

class ScopedFileSizeLimit {
public:
    explicit ScopedFileSizeLimit(rlim_t softLimitBytes) {
        if (::getrlimit(RLIMIT_FSIZE, &previousLimit) != 0) {
            return;
        }
        if (previousLimit.rlim_cur != RLIM_INFINITY && previousLimit.rlim_cur <= softLimitBytes) {
            return;
        }
        struct sigaction ignoreAct {};
        ignoreAct.sa_handler = SIG_IGN;
        ::sigemptyset(&ignoreAct.sa_mask);
        if (::sigaction(SIGXFSZ, &ignoreAct, &previousAction) != 0) {
            return;
        }
        rlimit newLimit = previousLimit;
        newLimit.rlim_cur = softLimitBytes;
        if (::setrlimit(RLIMIT_FSIZE, &newLimit) != 0) {
            ::sigaction(SIGXFSZ, &previousAction, nullptr);
            return;
        }
        active = true;
    }

    ~ScopedFileSizeLimit() {
        if (active) {
            ::setrlimit(RLIMIT_FSIZE, &previousLimit);
            ::sigaction(SIGXFSZ, &previousAction, nullptr);
        }
    }

    ScopedFileSizeLimit(const ScopedFileSizeLimit&) = delete;
    ScopedFileSizeLimit& operator=(const ScopedFileSizeLimit&) = delete;
    ScopedFileSizeLimit(ScopedFileSizeLimit&&) = delete;
    ScopedFileSizeLimit& operator=(ScopedFileSizeLimit&&) = delete;

    [[nodiscard]] bool isActive() const noexcept { return active; }

private:
    rlimit previousLimit{};
    struct sigaction previousAction {};
    bool active = false;
};

size_t countDirectoryEntries(const fs::path& dir) {
    size_t count = 0;
    for (const auto& entry : fs::directory_iterator(dir)) {
        (void)entry;
        ++count;
    }
    return count;
}

void expectMoveOntoLinkOrTargetRejected(const fs::path& link, const fs::path& target) {
    ASSERT_TRUE(utils::writeTextFile(target, "keep"));
    fs::create_symlink(target, link);

    // The third path names the target only after its missing folder has been created.
    for (const auto& destination : {link, target, target.parent_path() / "missing" / ".." / target.filename()}) {
        EXPECT_EQ(utils::moveFile(link, destination),
                  std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument))) << destination;
        EXPECT_EQ(utils::readTextFile(target), "keep");
        EXPECT_EQ(utils::readSymlink(link), target);
    }
}

} // namespace

class FilesystemOperationsTest : public TempDirTest {};

TEST_F(FilesystemOperationsTest, CreateDirectories) {
    fs::path newDir = testDir / "a" / "b" / "c";
    auto result = utils::createDirectories(newDir);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(fs::is_directory(newDir));
}

TEST_F(FilesystemOperationsTest, CreateDirectoriesExisting) {
    fs::path newDir = testDir / "a" / "b" / "c";
    ASSERT_TRUE(utils::createDirectories(newDir).has_value());
    auto result = utils::createDirectories(newDir); // Try to create it again
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(fs::is_directory(newDir));
}

TEST_F(FilesystemOperationsTest, CreateDirectoriesErrorHandling) {
    fs::path fileAsIntermediateDir = testDir / "file_here";
    std::ofstream(fileAsIntermediateDir) << "content";

    EXPECT_EQ(utils::createDirectories(fileAsIntermediateDir),
              std::unexpected(utils::make_error_code(utils::UtilsError::fileAlreadyExists)));

    auto pathToCreate = fileAsIntermediateDir / "sub_dir" / "another_sub";
    auto result = utils::createDirectories(pathToCreate);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), std::errc::not_a_directory);

    fs::remove(fileAsIntermediateDir);

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    fs::path noWriteParent = testDir / "no_write_parent";
    fs::create_directory(noWriteParent);
    const ScopedPermissionsGuard guard(noWriteParent, fs::perms::owner_read);

    auto inaccessibleSubDir = noWriteParent / "new_dir";
    result = utils::createDirectories(inaccessibleSubDir);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

TEST_F(FilesystemOperationsTest, RemoveFile) {
    fs::path file = testDir / "file.txt";
    {
        std::ofstream ofs(file);
        ofs << "test";
    }
    ASSERT_TRUE(fs::exists(file));
    auto result = utils::remove(file);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(fs::exists(file));
}

TEST_F(FilesystemOperationsTest, RemoveDirectoryRecursively) {
    fs::path dir = testDir / "a" / "b";
    fs::create_directories(dir);
    fs::path file = dir / "file.txt";
    {
        std::ofstream ofs(file);
        ofs << "test";
    }
    ASSERT_TRUE(fs::exists(testDir / "a"));
    auto result = utils::remove(testDir / "a", true);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(fs::exists(testDir / "a"));
}

TEST_F(FilesystemOperationsTest, RemoveErrorHandling) {
    auto nonExistent = testDir / "no_such_thing";
    auto result = utils::remove(nonExistent, false);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    fs::path readOnlyDir = testDir / "read_only_dir";
    fs::create_directory(readOnlyDir);
    auto protectedFile = readOnlyDir / "protected.txt";
    std::ofstream(protectedFile) << "secret";

    const ScopedPermissionsGuard guard(readOnlyDir, fs::perms::owner_read | fs::perms::owner_exec);

    result = utils::remove(protectedFile, false);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

TEST_F(FilesystemOperationsTest, ListDirectory) {
    fs::path file1 = testDir / "file1.txt";
    fs::path file2 = testDir / "file2.txt";
    fs::path dir = testDir / "sub";
    fs::create_directory(dir);
    {
        std::ofstream ofs(file1);
        ofs << "1";
    }
    {
        std::ofstream ofs(file2);
        ofs << "2";
    }

    auto result = utils::listDirectory(testDir);
    ASSERT_TRUE(result.has_value());
    auto entries = result.value();
    ASSERT_EQ(entries.size(), 3);
    EXPECT_NE(std::ranges::find(entries, file1), entries.end());
    EXPECT_NE(std::ranges::find(entries, file2), entries.end());
    EXPECT_NE(std::ranges::find(entries, dir), entries.end());
}

TEST_F(FilesystemOperationsTest, ListDirectoryErrorHandling) {
    auto nonExistentDir = testDir / "no_such_dir";
    auto result = utils::listDirectory(nonExistentDir);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    auto fileInsteadOfDir = testDir / "my_file.txt";
    std::ofstream(fileInsteadOfDir) << "content";
    
    result = utils::listDirectory(fileInsteadOfDir);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::notADirectory));

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    fs::path inaccessibleDir = testDir / "inaccessible_for_list";
    fs::create_directory(inaccessibleDir);
    const ScopedPermissionsGuard guard(inaccessibleDir, fs::perms::none);

    auto resultInacc = utils::listDirectory(inaccessibleDir);
    ASSERT_FALSE(resultInacc.has_value());
    EXPECT_TRUE(resultInacc.error() == std::errc::permission_denied);
}

TEST_F(FilesystemOperationsTest, BareDestinationNamesUseCurrentDirectory) {
    const auto original = fs::current_path();
    const auto source = testDir / "source";
    for (const auto& [name, operation] : destinationOperations) {
        SCOPED_TRACE(name);
        if (operation == utils::createSymlink && !canCreateSymlinks()) {
            GTEST_SKIP() << "Symlink creation not supported.";
        }
        ASSERT_TRUE(utils::writeTextFile(source, "content"));
        fs::current_path(testDir);
        const auto result = operation(source, name);
        fs::current_path(original);
        EXPECT_TRUE(result);
        EXPECT_EQ(utils::readTextFile(testDir / name), "content");
    }
}

TEST_F(FilesystemOperationsTest, CopyFile) {
    auto src = testDir / "src.txt";
    auto dst = testDir / "dst.txt";
    std::string content = "copy me";
    std::ofstream(src) << content;

    auto copyResult = utils::copyFile(src, dst);
    ASSERT_TRUE(copyResult.has_value());
    ASSERT_TRUE(fs::exists(dst));
    auto readRes = utils::readTextFile(dst);
    ASSERT_TRUE(readRes);
    EXPECT_EQ(readRes.value(), content);
}

TEST_F(FilesystemOperationsTest, CopyFileParentDirectoryCreation) {
    auto sourceFile = testDir / "source.txt";
    std::ofstream(sourceFile) << "original content";

    auto destinationDir = testDir / "new_parent" / "sub_folder";
    auto destinationFile = destinationDir / "destination.txt";

    auto result = utils::copyFile(sourceFile, destinationFile);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(fs::exists(destinationFile));
    EXPECT_TRUE(fs::exists(destinationDir));
    
    auto readResult = utils::readTextFile(destinationFile);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), "original content");

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    fs::path restrictedParent = testDir / "restricted_copy_target";
    fs::create_directory(restrictedParent);
    const ScopedPermissionsGuard guard(restrictedParent, fs::perms::owner_read);

    auto inaccessibleDestination = restrictedParent / "sub_dir" / "file.txt";
    result = utils::copyFile(sourceFile, inaccessibleDestination);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

TEST_F(FilesystemOperationsTest, CopyFileRejectsDirectorySource) {
    auto sourceDir = testDir / "source_dir";
    fs::create_directories(sourceDir / "child");
    std::ofstream(sourceDir / "child" / "file.txt") << "data";

    auto destinationFile = testDir / "copied.txt";
    auto result = utils::copyFile(sourceDir, destinationFile);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    EXPECT_FALSE(fs::exists(destinationFile));
}

TEST_F(FilesystemOperationsTest, MoveFile) {
    fs::path source = testDir / "source_mv.txt";
    fs::path dest = testDir / "dest_mv.txt";
    const std::string content = "test";
    {
        std::ofstream ofs(source);
        ofs << content;
    }

    auto result = utils::moveFile(source, dest);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(fs::exists(source));
    EXPECT_TRUE(fs::exists(dest));
    auto readRes = utils::readTextFile(dest);
    ASSERT_TRUE(readRes.has_value());
    EXPECT_EQ(readRes.value(), content);
}

TEST_F(FilesystemOperationsTest, MoveMissingSourceCreatesNothing) {
    const fs::path source = testDir / "missing";
    EXPECT_EQ(utils::moveFile(source, source / ".." / "output"),
              std::unexpected(utils::make_error_code(utils::UtilsError::fileNotFound)));
    EXPECT_TRUE(fs::is_empty(testDir));
}

TEST_F(FilesystemOperationsTest, MoveAndRemoveRejectEmbeddedNulPaths) {
    const fs::path prefixFile = testDir / "report";
    const std::string originalContent = "keep intact";
    ASSERT_TRUE(utils::writeTextFile(prefixFile, originalContent).has_value());

    const fs::path otherFile = testDir / "other.txt";
    ASSERT_TRUE(utils::writeTextFile(otherFile, "other").has_value());

    std::string rawWithNul = prefixFile.native();
    rawWithNul.push_back('\0');
    rawWithNul.append(".old");
    const fs::path badPath(rawWithNul);

    auto removeRes = utils::remove(badPath, false);
    ASSERT_FALSE(removeRes.has_value());
    EXPECT_EQ(removeRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto moveSrcRes = utils::moveFile(badPath, testDir / "dest_from_bad.txt");
    ASSERT_FALSE(moveSrcRes.has_value());
    EXPECT_EQ(moveSrcRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto moveDstRes = utils::moveFile(otherFile, badPath);
    ASSERT_FALSE(moveDstRes.has_value());
    EXPECT_EQ(moveDstRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto prefixRead = utils::readTextFile(prefixFile);
    ASSERT_TRUE(prefixRead.has_value());
    EXPECT_EQ(prefixRead.value(), originalContent);
    EXPECT_TRUE(fs::exists(otherFile));
}

using MoveOntoItselfTest = TempDirTest;

TEST_F(MoveOntoItselfTest, RefusesMovingSymlinkOntoItselfOrItsTarget) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }
    expectMoveOntoLinkOrTargetRejected(testDir / "link", testDir / "target");
}

TEST_F(MoveOntoItselfTest, RefusesMovingFileOntoTheSameFile) {
    const fs::path file = testDir / "file";
    const fs::path link = testDir / "hard_link";
    ASSERT_TRUE(utils::writeTextFile(file, "keep"));
    fs::create_hard_link(file, link);
    const auto invalid = std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));

    for (const auto& source : {file, link}) {
        EXPECT_EQ(utils::moveFile(source, file), invalid) << source;
        EXPECT_EQ(utils::readTextFile(source), "keep");
    }
    EXPECT_EQ(utils::readTextFile(file), "keep");
}

TEST_F(MoveOntoItselfTest, ReplacesSymlinkWithItsTarget) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path target = testDir / "target";
    const fs::path link = testDir / "link";
    ASSERT_TRUE(utils::writeTextFile(target, "keep"));
    fs::create_symlink(target, link);

    ASSERT_TRUE(utils::moveFile(target, link));
    EXPECT_FALSE(fs::exists(target));
    EXPECT_EQ(fs::symlink_status(link).type(), fs::file_type::regular);
    EXPECT_EQ(utils::readTextFile(link), "keep");
}

using PathSpellingTest = TempDirTest;

TEST_F(PathSpellingTest, RemoveChecksTheLastComponentBeforeDeleting) {
    const fs::path folder = testDir / "folder";
    ASSERT_TRUE(fs::create_directories(folder / "child"));
    ASSERT_TRUE(utils::writeTextFile(folder / "report", "keep"));
    const auto invalid = std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));
    const auto notDir = std::unexpected(utils::make_error_code(utils::UtilsError::notADirectory));

    for (const auto& [name, expected] : {
             std::pair{".", invalid}, std::pair{"./", invalid},
             std::pair{"child/..", invalid}, std::pair{"child/..///", invalid},
             std::pair{"report/", notDir},
         }) {
        for (const bool recursive : {false, true}) {
            EXPECT_EQ(utils::remove(folder / name, recursive), expected) << name;
            EXPECT_EQ(utils::readTextFile(folder / "report"), "keep");
        }
    }

    EXPECT_TRUE(utils::remove(folder / "child/"));
    EXPECT_FALSE(fs::exists(folder / "child"));
    EXPECT_TRUE(utils::remove(testDir / "folder/", true));
    EXPECT_FALSE(fs::exists(folder));
}

TEST_F(PathSpellingTest, DestinationsRequireAFilenameBeforeCreatingParents) {
    const fs::path source = testDir / "source";
    ASSERT_TRUE(utils::writeTextFile(source, "keep"));
    const auto invalid = std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));

    for (const auto& [name, operation] : destinationOperations) {
        const fs::path missing = testDir / name;
        for (const auto* spelling : invalidDestinationNames) {
            const fs::path destination = missing / "nested" / spelling;
            SCOPED_TRACE(destination);
            EXPECT_EQ(operation(source, destination), invalid);
            EXPECT_FALSE(fs::exists(missing));
        }
        EXPECT_EQ(utils::readTextFile(source), "keep");
    }
}

TEST_F(PathSpellingTest, DestinationsRequireAFilenameWithExistingParents) {
    const fs::path source = testDir / "source";
    const fs::path existing = testDir / "existing";
    ASSERT_TRUE(utils::writeTextFile(source, "keep"));
    ASSERT_TRUE(fs::create_directory(existing));
    const auto invalid = std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));

    for (const auto& [name, operation] : destinationOperations) {
        SCOPED_TRACE(name);
        for (const auto* spelling : invalidDestinationNames) {
            const fs::path destination = existing / spelling;
            EXPECT_EQ(operation(source, destination), invalid) << destination;
        }
        EXPECT_TRUE(fs::is_empty(existing));
        EXPECT_EQ(utils::readTextFile(source), "keep");
    }
}

TEST_F(PathSpellingTest, RegularFileUsedAsDirectoryReturnsNotADirectory) {
    ASSERT_TRUE(utils::writeTextFile(testDir / "plain", "keep"));
    const auto notDir = std::unexpected(utils::make_error_code(utils::UtilsError::notADirectory));
    for (const auto* name : {"plain/child", "plain/"}) {
        const fs::path source = testDir / name;
        EXPECT_EQ(utils::listDirectory(source), notDir) << name;
        EXPECT_EQ(utils::moveFile(source, testDir / "new/output"), notDir) << name;
        EXPECT_FALSE(fs::exists(testDir / "new"));
        EXPECT_EQ(utils::readTextFile(testDir / "plain"), "keep");
    }
}

using EmbeddedNulTest = TempDirTest;

TEST_F(EmbeddedNulTest, RejectsDirectoryAndFileOperationsBeforeCreatingParents) {
    const fs::path file = testDir / "real.txt";
    ASSERT_TRUE(utils::writeTextFile(file, "original"));
    const fs::path parent = testDir / "new";
    const fs::path dest = parent / "output";
    const fs::path badFile = file.native() + '\0' + "x";
    const fs::path badDest = dest.native() + '\0' + "x";
    const fs::path badDir = testDir.native() + '\0' + "x";
    const auto invalid = std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));

    EXPECT_EQ(utils::listDirectory(badDir), invalid);
    EXPECT_EQ(utils::traverseDirectory(badDir, [](const auto&) { return utils::TraversalControl::stop; }), invalid);
    EXPECT_EQ(utils::createDirectories(parent.native() + '\0' + "x"), invalid);
    EXPECT_EQ(utils::copyFile(badFile, dest), invalid);
    EXPECT_EQ(utils::copyFile(file, badDest), invalid);
    EXPECT_EQ(utils::createSymlink(badFile, dest), invalid);
    EXPECT_EQ(utils::createSymlink(file, badDest), invalid);
    EXPECT_FALSE(fs::exists(parent));
}

TEST_F(EmbeddedNulTest, RejectsReadingLinkByTruncatedName) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }
    const fs::path link = testDir / "link";
    fs::create_symlink("target", link);
    EXPECT_EQ(utils::readSymlink(link.native() + '\0' + "x"),
              std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument)));
}

class CrossFilesystemMoveTest : public TempDirTest {
protected:
    fs::path otherFsDir;

    void SetUp() override {
        TempDirTest::SetUp();

        struct stat testDirStat {};
        ASSERT_EQ(::stat(testDir.c_str(), &testDirStat), 0);

        std::error_code cwdEc;
        const fs::path cwd = fs::current_path(cwdEc);
        if (!cwdEc) {
            otherFsDir = tryCreateDirOnDifferentDevice(cwd, testDirStat.st_dev);
        }
        if (otherFsDir.empty()) {
            otherFsDir = tryCreateDirOnDifferentDevice(fs::path("/dev/shm"), testDirStat.st_dev);
        }
        if (otherFsDir.empty()) {
            GTEST_SKIP() << "Two folders on different filesystems (distinct st_dev) are unavailable.";
        }
    }

    void TearDown() override {
        if (!otherFsDir.empty()) {
            std::error_code ec;
            fs::remove_all(otherFsDir, ec);
            otherFsDir.clear();
        }
        TempDirTest::TearDown();
    }
};

TEST_F(CrossFilesystemMoveTest, RefusesMovingSymlinkOntoItselfOrItsTarget) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }
    expectMoveOntoLinkOrTargetRejected(testDir / "link", otherFsDir / "target");
}

TEST_F(CrossFilesystemMoveTest, MovesRegularFileWithContentPermissionsAndMtime) {
    const fs::path source = testDir / "source_payload.bin";
    const fs::path dest = otherFsDir / "nested" / "dest_payload.bin";

    std::string payload;
    payload.reserve(crossFsPayloadSize);
    for (size_t i = 0; i < crossFsPayloadSize; ++i) {
        payload.push_back(static_cast<char>(i % crossFsByteModulus));
    }
    ASSERT_TRUE(utils::writeTextFile(source, payload).has_value());
    ASSERT_EQ(::chmod(source.c_str(), customFileMode | S_ISUID), 0);

    const std::array<timespec, 2> sourceTimes = {
        timespec{.tv_sec = fixedMtimeSec + 1, .tv_nsec = 0},
        timespec{.tv_sec = fixedMtimeSec, .tv_nsec = 0},
    };
    ASSERT_EQ(::utimensat(AT_FDCWD, source.c_str(), sourceTimes.data(), 0), 0);

    auto result = utils::moveFile(source, dest);
    ASSERT_TRUE(result.has_value()) << result.error().message();

    EXPECT_EQ(fs::symlink_status(source).type(), fs::file_type::not_found);
    EXPECT_EQ(fs::symlink_status(dest).type(), fs::file_type::regular);

    auto readRes = utils::readTextFile(dest);
    ASSERT_TRUE(readRes.has_value());
    EXPECT_EQ(readRes.value(), payload);

    struct stat destStat {};
    ASSERT_EQ(::lstat(dest.c_str(), &destStat), 0);
    EXPECT_EQ(destStat.st_mode & modeMask, customFileMode);
    EXPECT_EQ(destStat.st_mtim.tv_sec, fixedMtimeSec);
    EXPECT_EQ(countDirectoryEntries(dest.parent_path()), 1U);
}

TEST_F(CrossFilesystemMoveTest, MovesSymlinkAsSymlink) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path realTarget = testDir / "target.txt";
    ASSERT_TRUE(utils::writeTextFile(realTarget, "target payload").has_value());

    const fs::path srcLink = testDir / "src_link";
    const fs::path dstLink = otherFsDir / "dst_link";
    std::error_code ec;
    fs::create_symlink(realTarget, srcLink, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto res = utils::moveFile(srcLink, dstLink);
    ASSERT_TRUE(res.has_value()) << res.error().message();

    EXPECT_EQ(fs::symlink_status(srcLink).type(), fs::file_type::not_found);
    EXPECT_EQ(fs::symlink_status(dstLink).type(), fs::file_type::symlink);
    EXPECT_EQ(fs::read_symlink(dstLink), realTarget);
    auto targetContent = utils::readTextFile(realTarget);
    ASSERT_TRUE(targetContent.has_value());
    EXPECT_EQ(targetContent.value(), "target payload");

    const fs::path danglingTarget = "relative/missing_target";
    const fs::path srcDangling = testDir / "dangling_src";
    const fs::path dstDangling = otherFsDir / "dangling_dst";
    fs::create_symlink(danglingTarget, srcDangling, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto danglingRes = utils::moveFile(srcDangling, dstDangling);
    ASSERT_TRUE(danglingRes.has_value()) << danglingRes.error().message();

    EXPECT_EQ(fs::symlink_status(srcDangling).type(), fs::file_type::not_found);
    EXPECT_EQ(fs::symlink_status(dstDangling).type(), fs::file_type::symlink);
    EXPECT_EQ(fs::read_symlink(dstDangling), danglingTarget);
}

TEST_F(CrossFilesystemMoveTest, ReplacesExistingFileAndSymlinkWithoutTouchingLinkTarget) {
    const fs::path srcFile = testDir / "new_file.txt";
    const fs::path existingDest = otherFsDir / "existing_dest.txt";
    ASSERT_TRUE(utils::writeTextFile(srcFile, "replacement content").has_value());
    ASSERT_TRUE(utils::writeTextFile(existingDest, "old content").has_value());

    auto overwriteRes = utils::moveFile(srcFile, existingDest);
    ASSERT_TRUE(overwriteRes.has_value()) << overwriteRes.error().message();
    EXPECT_EQ(fs::symlink_status(srcFile).type(), fs::file_type::not_found);
    auto destContent = utils::readTextFile(existingDest);
    ASSERT_TRUE(destContent.has_value());
    EXPECT_EQ(destContent.value(), "replacement content");

    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path linkTarget = otherFsDir / "link_target.txt";
    const fs::path destLink = otherFsDir / "dest_link";
    const fs::path srcForLink = testDir / "src_for_link.txt";
    ASSERT_TRUE(utils::writeTextFile(linkTarget, "keep target intact").has_value());
    ASSERT_TRUE(utils::writeTextFile(srcForLink, "moved regular file").has_value());

    std::error_code ec;
    fs::create_symlink(linkTarget, destLink, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto replaceLinkRes = utils::moveFile(srcForLink, destLink);
    ASSERT_TRUE(replaceLinkRes.has_value()) << replaceLinkRes.error().message();

    EXPECT_EQ(fs::symlink_status(srcForLink).type(), fs::file_type::not_found);
    EXPECT_EQ(fs::symlink_status(destLink).type(), fs::file_type::regular);
    auto replacedContent = utils::readTextFile(destLink);
    ASSERT_TRUE(replacedContent.has_value());
    EXPECT_EQ(replacedContent.value(), "moved regular file");

    auto untouchedTarget = utils::readTextFile(linkTarget);
    ASSERT_TRUE(untouchedTarget.has_value());
    EXPECT_EQ(untouchedTarget.value(), "keep target intact");
}

TEST_F(CrossFilesystemMoveTest, FailedCopyPreservesSourceAndExistingDestination) {
    const fs::path source = testDir / "large_src.bin";
    const fs::path destDir = otherFsDir / "dest_slot";
    ASSERT_TRUE(fs::create_directory(destDir));
    const fs::path dest = destDir / "existing.bin";

    const std::string sourceContent(truncatedMovePayloadSize, 'A');
    const std::string destOriginal = "existing destination bytes";
    ASSERT_TRUE(utils::writeTextFile(source, sourceContent).has_value());
    ASSERT_TRUE(utils::writeTextFile(dest, destOriginal).has_value());

    utils::Result<void> moveResult;
    {
        ScopedFileSizeLimit limit(fsizeLimitBytes);
        if (!limit.isActive()) {
            GTEST_SKIP() << "Unable to lower RLIMIT_FSIZE for partial-write failure test.";
        }
        moveResult = utils::moveFile(source, dest);
    }

    ASSERT_FALSE(moveResult.has_value());
    EXPECT_EQ(moveResult.error(), std::errc::file_too_large);

    auto srcRead = utils::readTextFile(source);
    ASSERT_TRUE(srcRead.has_value());
    EXPECT_EQ(srcRead.value(), sourceContent);

    auto dstRead = utils::readTextFile(dest);
    ASSERT_TRUE(dstRead.has_value());
    EXPECT_EQ(dstRead.value(), destOriginal);

    // No staged temporary file may remain beside the destination.
    EXPECT_EQ(countDirectoryEntries(destDir), 1U);
}

TEST_F(CrossFilesystemMoveTest, SourceChangedDuringCopyPreservesBothFiles) {
    // The parent must see the child's changes in the same fixture directories.
    GTEST_FLAG_SET(death_test_style, "fast");

    const fs::path source = testDir / "source";
    const fs::path replacement = testDir / "replacement";
    const fs::path dest = otherFsDir / "dest";
    ASSERT_TRUE(utils::writeTextFile(dest, "keep"));

    // Another file of the same length and time, then other text in the same file.
    constexpr std::array<void (*)(int), 2> changes{
        [](int) { ::rename("replacement", "source"); },
        [](int) {
            const int fd = ::open("source", O_WRONLY | O_CLOEXEC);
            if (::write(fd, "new", 3) != 3 || ::close(fd) != 0) ::_exit(EXIT_FAILURE);
        },
    };
    for (const auto change : changes) {
        // An open folder sends its signals only to the first process that asks for them.
        const utils::ScopedFd dir(::open(otherFsDir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        ASSERT_GE(dir.get(), 0);
        if (::fcntl(dir.get(), F_NOTIFY, 0) != 0) {
            GTEST_SKIP() << "Directory notifications are unavailable.";
        }

        ASSERT_TRUE(utils::writeTextFile(source, "old"));
        ASSERT_TRUE(utils::writeTextFile(replacement, "new"));
        fs::last_write_time(source, fs::last_write_time(source) - std::chrono::hours{1});
        fs::last_write_time(replacement, fs::last_write_time(source));

        // A one-shot notification interrupts the child on the first write in the
        // destination folder, so the change needs no delay or large file.
        ASSERT_EXIT({
            fs::current_path(testDir);
            struct sigaction action {};
            action.sa_handler = change;
            ::sigemptyset(&action.sa_mask);
            if (::sigaction(SIGIO, &action, nullptr) != 0 || ::fcntl(dir.get(), F_NOTIFY, DN_MODIFY) != 0) {
                ::_exit(EXIT_FAILURE);
            }
            const auto result = utils::moveFile("source", dest);
            ::_exit(!result && result.error() == std::errc::device_or_resource_busy ? EXIT_SUCCESS : EXIT_FAILURE);
        }, testing::ExitedWithCode(EXIT_SUCCESS), "");

        EXPECT_EQ(utils::readTextFile(source), "new");
        EXPECT_EQ(utils::readTextFile(dest), "keep");
        EXPECT_EQ(countDirectoryEntries(otherFsDir), 1U);
    }
}

TEST_F(CrossFilesystemMoveTest, FailingDestinationDirectoryPreservesBothAndCleansStaged) {
    const fs::path source = testDir / "src_to_dir.txt";
    const fs::path destParent = otherFsDir / "dir_case";
    const fs::path destAsDir = destParent / "existing_dir";
    ASSERT_TRUE(fs::create_directories(destAsDir));
    const fs::path insideFile = destAsDir / "inside.txt";
    ASSERT_TRUE(utils::writeTextFile(source, "source bytes").has_value());
    ASSERT_TRUE(utils::writeTextFile(insideFile, "directory child").has_value());

    auto res = utils::moveFile(source, destAsDir);
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), std::errc::is_a_directory);

    auto srcRead = utils::readTextFile(source);
    ASSERT_TRUE(srcRead.has_value());
    EXPECT_EQ(srcRead.value(), "source bytes");

    auto childRead = utils::readTextFile(insideFile);
    ASSERT_TRUE(childRead.has_value());
    EXPECT_EQ(childRead.value(), "directory child");
    EXPECT_EQ(countDirectoryEntries(destParent), 1U);
}

TEST_F(CrossFilesystemMoveTest, RefusesMovingDirectoryAcrossFilesystems) {
    const fs::path srcDir = testDir / "src_folder";
    ASSERT_TRUE(fs::create_directory(srcDir));
    ASSERT_TRUE(utils::writeTextFile(srcDir / "item.txt", "keep").has_value());
    const fs::path dstDir = otherFsDir / "dst_folder";

    auto res = utils::moveFile(srcDir, dstDir);
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    EXPECT_TRUE(fs::is_directory(srcDir));
    EXPECT_TRUE(fs::exists(srcDir / "item.txt"));
    EXPECT_EQ(fs::symlink_status(dstDir).type(), fs::file_type::not_found);
}

TEST_F(CrossFilesystemMoveTest, SourceUnlinkFailureReturnsErrorAndLeavesBothCopies) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root.";
    }

    const fs::path lockedDir = testDir / "locked_src_dir";
    ASSERT_TRUE(fs::create_directory(lockedDir));
    const fs::path source = lockedDir / "locked_src.txt";
    const fs::path dest = otherFsDir / "copied_dest.txt";
    ASSERT_TRUE(utils::writeTextFile(source, "both copies remain").has_value());

    utils::Result<void> res;
    {
        const ScopedPermissionsGuard lockGuard(lockedDir, fs::perms::owner_read | fs::perms::owner_exec);
        res = utils::moveFile(source, dest);
    }

    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), std::errc::permission_denied);

    auto srcRead = utils::readTextFile(source);
    ASSERT_TRUE(srcRead.has_value());
    EXPECT_EQ(srcRead.value(), "both copies remain");

    auto dstRead = utils::readTextFile(dest);
    ASSERT_TRUE(dstRead.has_value());
    EXPECT_EQ(dstRead.value(), "both copies remain");
}

class RemoveLinkTest : public TempDirTest {};

TEST_F(RemoveLinkTest, TrailingSlashesStillRemoveOnlyTheLink) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }
    const fs::path target = testDir / "target";
    ASSERT_TRUE(fs::create_directory(target));
    ASSERT_TRUE(utils::writeTextFile(target / "child", "keep"));
    const fs::path link = testDir / "link";
    for (const auto& [suffix, recursive] : {std::pair{"/", true}, std::pair{"///", false}}) {
        fs::create_directory_symlink(target, link);
        EXPECT_TRUE(utils::remove(link.native() + suffix, recursive));
        EXPECT_EQ(utils::readTextFile(target / "child"), "keep");
        ASSERT_EQ(fs::symlink_status(link).type(), fs::file_type::not_found);
    }
}

TEST_F(RemoveLinkTest, RemovesDanglingSymlink) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    std::error_code ec;
    const fs::path danglingNonRec = testDir / "dangling_link";
    fs::create_symlink(testDir / "missing_target", danglingNonRec, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto res = utils::remove(danglingNonRec, false);
    ASSERT_TRUE(res.has_value()) << res.error().message();
    EXPECT_EQ(fs::symlink_status(danglingNonRec).type(), fs::file_type::not_found);

    const fs::path danglingRec = testDir / "dangling_link_rec";
    fs::create_symlink(testDir / "missing_target_2", danglingRec, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto recRes = utils::remove(danglingRec, true);
    ASSERT_TRUE(recRes.has_value()) << recRes.error().message();
    EXPECT_EQ(fs::symlink_status(danglingRec).type(), fs::file_type::not_found);
}

TEST_F(RemoveLinkTest, RemovesSymlinkToPopulatedDirectoryWithoutTouchingTarget) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path targetDir = testDir / "populated_target_dir";
    ASSERT_TRUE(fs::create_directory(targetDir));
    const fs::path childFile = targetDir / "keep_me.txt";
    ASSERT_TRUE(utils::writeTextFile(childFile, "must survive").has_value());

    std::error_code ec;
    const fs::path linkNonRec = testDir / "link_to_dir";
    fs::create_symlink(targetDir, linkNonRec, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto res = utils::remove(linkNonRec, false);
    ASSERT_TRUE(res.has_value()) << res.error().message();
    EXPECT_EQ(fs::symlink_status(linkNonRec).type(), fs::file_type::not_found);
    EXPECT_TRUE(fs::is_directory(targetDir));
    auto childRead = utils::readTextFile(childFile);
    ASSERT_TRUE(childRead.has_value());
    EXPECT_EQ(childRead.value(), "must survive");

    const fs::path linkRec = testDir / "link_to_dir_rec";
    fs::create_symlink(targetDir, linkRec, ec);
    ASSERT_FALSE(ec) << ec.message();

    auto recRes = utils::remove(linkRec, true);
    ASSERT_TRUE(recRes.has_value()) << recRes.error().message();
    EXPECT_EQ(fs::symlink_status(linkRec).type(), fs::file_type::not_found);
    EXPECT_TRUE(fs::is_directory(targetDir));
    auto childReadAfterRec = utils::readTextFile(childFile);
    ASSERT_TRUE(childReadAfterRec.has_value());
    EXPECT_EQ(childReadAfterRec.value(), "must survive");
}

TEST_F(FilesystemOperationsTest, TraverseDirectory) {
    auto root = testDir / "traverse";
    ASSERT_TRUE(utils::createDirectories(root / "dir1" / "subdir1"));
    ASSERT_TRUE(utils::createDirectories(root / "dir2"));
    std::ofstream(root / "root_file.txt") << "r";
    std::ofstream(root / "dir1" / "d1_file.txt") << "d1";
    std::ofstream(root / "dir1" / "subdir1" / "sd1_file.txt") << "sd1";
    std::ofstream(root / "dir2" / "d2_file.txt") << "d2";

    std::vector<fs::path> visited;
    utils::TraversalOptions opts;
    opts.recursive = true;
    
    EXPECT_TRUE(utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, opts).has_value());
    
    EXPECT_EQ(visited.size(), 7);
}

TEST_F(FilesystemOperationsTest, TraverseDirectoryStop) {
    fs::path dirA = testDir / "a_stop";
    fs::path file1 = testDir / "file1_stop.txt";
    fs::create_directory(dirA);
    std::ofstream(file1) << "1";

    std::vector<fs::path> foundPaths;
    auto callback = [&](const fs::directory_entry& entry) {
        foundPaths.push_back(entry.path());
        return utils::TraversalControl::stop;
    };

    utils::TraversalOptions options;
    auto result = utils::traverseDirectory(testDir, callback, options);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::traversalStopped));
    EXPECT_EQ(foundPaths.size(), 1);
}

TEST_F(FilesystemOperationsTest, TraverseDirectorySkipDir) {
    const auto root = testDir / "traverse_skip";
    ASSERT_TRUE(utils::createDirectories(root / "dir1" / "subdir1"));
    ASSERT_TRUE(utils::createDirectories(root / "dir2" / "subdir2"));

    std::vector<fs::path> visited;
    EXPECT_TRUE(utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visited.push_back(entry.path());
        return utils::TraversalControl::skipDir;
    }).has_value());

    // The walk goes on with the next folder, whichever comes first.
    std::ranges::sort(visited);
    EXPECT_EQ(visited, (std::vector{root / "dir1", root / "dir2"}));
}

TEST_F(FilesystemOperationsTest, TraverseDirectoryMaxDepth) {
    const auto root = testDir / "traverse_maxdepth";
    const auto dir = root / "dir1";
    const auto subdir = dir / "subdir1";
    ASSERT_TRUE(utils::createDirectories(subdir));
    std::ofstream(root / "root_file.txt") << "r";
    std::ofstream(dir / "d1_file.txt") << "d1";
    std::ofstream(subdir / "sd1_file.txt") << "sd1";

    for (const auto& [depth, expected] : {
             std::pair{0, std::vector{dir, root / "root_file.txt"}},
             std::pair{1, std::vector{dir, dir / "d1_file.txt", subdir, root / "root_file.txt"}},
         }) {
        std::vector<fs::path> visited;
        const utils::TraversalOptions opts{.maxDepth = depth};
        EXPECT_TRUE(utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
            visited.push_back(entry.path());
            return utils::TraversalControl::Continue;
        }, opts).has_value());

        std::ranges::sort(visited);
        EXPECT_EQ(visited, expected) << "maxDepth = " << depth;
    }
}

TEST_F(FilesystemOperationsTest, TraverseDirectoryDoesNotFollowSymlinkedDirByDefault) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported (insufficient privileges or filesystem support).";
    }
    auto root = testDir / "traverse_symlink";
    ASSERT_TRUE(utils::createDirectories(root / "realdir"));
    std::ofstream(root / "realdir" / "inside_file.txt") << "x";

    std::error_code ec;
    fs::create_directory_symlink(root / "realdir", root / "linkdir", ec);
    ASSERT_FALSE(ec) << ec.message();

    std::vector<fs::path> visited;
    utils::TraversalOptions opts;
    opts.recursive = true; // followSymlinks defaults to false

    EXPECT_TRUE(utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, opts).has_value());

    int insideCount = 0;
    for (const auto& p : visited) {
        if (p.filename() == "inside_file.txt") ++insideCount;
    }
    // Reached exactly once via realdir; the symlinked linkdir must not be recursed.
    EXPECT_EQ(insideCount, 1);
}

TEST_F(FilesystemOperationsTest, TraverseDirectoryIncludeFilesOnly) {
    auto root = testDir / "traverse_filesonly";
    ASSERT_TRUE(utils::createDirectories(root / "dir1"));
    std::ofstream(root / "root_file.txt") << "r";
    std::ofstream(root / "dir1" / "d1_file.txt") << "d1";

    std::vector<fs::path> visited;
    utils::TraversalOptions opts;
    opts.recursive = true;
    opts.includeDirectories = false; // callback files only; dirs are still recursed

    EXPECT_TRUE(utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, opts).has_value());

    ASSERT_FALSE(visited.empty());
    for (const auto& p : visited) {
        EXPECT_FALSE(fs::is_directory(p)) << "directory leaked into files-only traversal: " << p;
    }
    bool sawRootFile = false;
    bool sawNestedFile = false;
    for (const auto& p : visited) {
        if (p.filename() == "root_file.txt") sawRootFile = true;
        if (p.filename() == "d1_file.txt") sawNestedFile = true;
    }
    EXPECT_TRUE(sawRootFile);
    EXPECT_TRUE(sawNestedFile); // recursion still descends despite the dir filter
}

TEST_F(FilesystemOperationsTest, TraverseDirectoryFilesOnlyNonRecursiveExcludesDirs) {
    // Regression: a shallow, files-only walk (recursive=false, includeDirectories=false)
    // must never invoke the callback on a subdirectory. Previously isDir was only computed
    // when includeDirectories || recursive was set, so with both off every subdirectory
    // entry was misclassified as a file and leaked into the callback.
    auto root = testDir / "traverse_filesonly_shallow";
    ASSERT_TRUE(utils::createDirectories(root / "subdir"));
    std::ofstream(root / "afile.txt") << "a";
    std::ofstream(root / "subdir" / "nested.txt") << "nested";

    std::vector<fs::path> visited;
    utils::TraversalOptions opts;
    opts.recursive = false;
    opts.includeDirectories = false;
    opts.includeFiles = true;

    EXPECT_TRUE(utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, opts).has_value());

    EXPECT_EQ(visited, std::vector{root / "afile.txt"});
}

TEST_F(FilesystemOperationsTest, SymlinkManagement) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported (insufficient privileges or filesystem support).";
    }

    auto targetPath = testDir / "target.txt";
    std::ofstream(targetPath) << "symlink target";

    auto linkPath = testDir / "link.txt";
    EXPECT_EQ(utils::readSymlink(linkPath), std::unexpected(std::errc::no_such_file_or_directory));

    auto createResult = utils::createSymlink(targetPath, linkPath);
    ASSERT_TRUE(createResult.has_value());
    
    auto readResult = utils::readSymlink(linkPath);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), targetPath);

    auto createAgainResult = utils::createSymlink(targetPath, linkPath);
    EXPECT_FALSE(createAgainResult.has_value());

    auto readNonLinkResult = utils::readSymlink(targetPath);
    EXPECT_FALSE(readNonLinkResult.has_value());

    auto danglingLink = testDir / "dangling";
    std::error_code ec;
    fs::create_symlink(testDir / "nonexistent_target", danglingLink, ec);
    ASSERT_FALSE(ec); // Creation should succeed even if target doesn't exist
    auto readDanglingResult = utils::readSymlink(danglingLink);
    ASSERT_TRUE(readDanglingResult.has_value());
    EXPECT_EQ(readDanglingResult.value(), testDir / "nonexistent_target");
}

class TraversalRobustnessTest : public TempDirTest {};

TEST_F(TraversalRobustnessTest, LinkThatLeadsNowhereIsReportedAsFile) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path root = testDir / "dangling_root";
    ASSERT_TRUE(fs::create_directory(root));
    ASSERT_TRUE(utils::writeTextFile(root / "a.txt", "a").has_value());
    ASSERT_TRUE(utils::writeTextFile(root / "z.txt", "z").has_value());

    std::error_code ec;
    const fs::path dangling = root / "dangling_link";
    fs::create_symlink(root / "missing_target", dangling, ec);
    ASSERT_FALSE(ec) << ec.message();
    const fs::path selfLink = root / "self_link";
    fs::create_symlink(selfLink, selfLink, ec);
    ASSERT_FALSE(ec) << ec.message();

    for (const bool followLinks : {false, true}) {
        std::vector<fs::path> visitedAll;
        utils::TraversalOptions allOpts;
        allOpts.followSymlinks = followLinks;

        auto allRes = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
            visitedAll.push_back(entry.path());
            return utils::TraversalControl::Continue;
        }, allOpts);
        ASSERT_TRUE(allRes.has_value()) << allRes.error().message();
        EXPECT_EQ(visitedAll.size(), 4U);
        EXPECT_NE(std::ranges::find(visitedAll, dangling), visitedAll.end());
        EXPECT_NE(std::ranges::find(visitedAll, selfLink), visitedAll.end());

        std::vector<fs::path> filesOnly;
        utils::TraversalOptions fileOpts;
        fileOpts.followSymlinks = followLinks;
        fileOpts.includeDirectories = false;
        fileOpts.includeFiles = true;

        auto filesRes = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
            filesOnly.push_back(entry.path());
            return utils::TraversalControl::Continue;
        }, fileOpts);
        ASSERT_TRUE(filesRes.has_value()) << filesRes.error().message();
        EXPECT_EQ(filesOnly.size(), 4U);
        EXPECT_NE(std::ranges::find(filesOnly, dangling), filesOnly.end());

        std::vector<fs::path> dirsOnly;
        utils::TraversalOptions dirOpts;
        dirOpts.followSymlinks = followLinks;
        dirOpts.includeDirectories = true;
        dirOpts.includeFiles = false;

        auto dirsRes = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
            dirsOnly.push_back(entry.path());
            return utils::TraversalControl::Continue;
        }, dirOpts);
        ASSERT_TRUE(dirsRes.has_value()) << dirsRes.error().message();
        EXPECT_TRUE(dirsOnly.empty());
    }
}

TEST_F(TraversalRobustnessTest, SymlinkToDirectoryReportedAsFileWhenNotFollowing) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path root = testDir / "nofollow_link_type";
    ASSERT_TRUE(fs::create_directories(root / "realdir"));
    ASSERT_TRUE(utils::writeTextFile(root / "realdir" / "inside.txt", "data").has_value());

    std::error_code ec;
    const fs::path linkDir = root / "linkdir";
    fs::create_directory_symlink(root / "realdir", linkDir, ec);
    ASSERT_FALSE(ec) << ec.message();

    std::vector<fs::path> filesVisited;
    utils::TraversalOptions fileOpts;
    fileOpts.recursive = true;
    fileOpts.followSymlinks = false;
    fileOpts.includeDirectories = false;
    fileOpts.includeFiles = true;

    auto filesRes = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        filesVisited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, fileOpts);
    ASSERT_TRUE(filesRes.has_value()) << filesRes.error().message();
    EXPECT_EQ(filesVisited.size(), 2U);
    EXPECT_NE(std::ranges::find(filesVisited, linkDir), filesVisited.end());
    EXPECT_NE(std::ranges::find(filesVisited, root / "realdir" / "inside.txt"), filesVisited.end());

    std::vector<fs::path> dirsVisited;
    utils::TraversalOptions dirOpts;
    dirOpts.recursive = true;
    dirOpts.followSymlinks = false;
    dirOpts.includeDirectories = true;
    dirOpts.includeFiles = false;

    auto dirsRes = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        dirsVisited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, dirOpts);
    ASSERT_TRUE(dirsRes.has_value()) << dirsRes.error().message();
    ASSERT_EQ(dirsVisited.size(), 1U);
    EXPECT_EQ(dirsVisited.front(), root / "realdir");
}

TEST_F(TraversalRobustnessTest, FollowSymlinksBreaksAncestorCycleAfterReportingLinkOnce) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path root = testDir / "cycle_root";
    const fs::path sub = root / "sub";
    ASSERT_TRUE(fs::create_directories(sub));
    const fs::path file = sub / "leaf.txt";
    ASSERT_TRUE(utils::writeTextFile(file, "leaf").has_value());

    std::error_code ec;
    const fs::path toRoot = sub / "to_root";
    const fs::path toSelf = sub / "to_self";
    fs::create_directory_symlink(root, toRoot, ec);
    ASSERT_FALSE(ec) << ec.message();
    fs::create_directory_symlink(sub, toSelf, ec);
    ASSERT_FALSE(ec) << ec.message();

    std::vector<fs::path> visited;
    utils::TraversalOptions opts;
    opts.recursive = true;
    opts.followSymlinks = true;
    opts.maxDepth = -1;

    auto res = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visited.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, opts);
    ASSERT_TRUE(res.has_value()) << res.error().message();

    EXPECT_EQ(visited.size(), 4U);
    EXPECT_EQ(std::ranges::count(visited, sub), 1);
    EXPECT_EQ(std::ranges::count(visited, file), 1);
    EXPECT_EQ(std::ranges::count(visited, toRoot), 1);
    EXPECT_EQ(std::ranges::count(visited, toSelf), 1);
}

TEST_F(TraversalRobustnessTest, FollowSymlinksTraversesNonCycleSiblingLink) {
    if (!canCreateSymlinks()) {
        GTEST_SKIP() << "Symlink creation not supported.";
    }

    const fs::path root = testDir / "diamond_root";
    const fs::path targetDir = root / "target_dir";
    ASSERT_TRUE(fs::create_directories(targetDir));
    ASSERT_TRUE(utils::writeTextFile(targetDir / "item.txt", "x").has_value());

    std::error_code ec;
    fs::create_directory_symlink(targetDir, root / "alias_dir", ec);
    ASSERT_FALSE(ec) << ec.message();

    std::vector<fs::path> visitedFiles;
    utils::TraversalOptions opts;
    opts.recursive = true;
    opts.followSymlinks = true;
    opts.includeDirectories = false;
    opts.includeFiles = true;

    auto res = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
        visitedFiles.push_back(entry.path());
        return utils::TraversalControl::Continue;
    }, opts);
    ASSERT_TRUE(res.has_value()) << res.error().message();

    EXPECT_EQ(visitedFiles.size(), 2U);
    EXPECT_NE(std::ranges::find(visitedFiles, targetDir / "item.txt"), visitedFiles.end());
    EXPECT_NE(std::ranges::find(visitedFiles, root / "alias_dir" / "item.txt"), visitedFiles.end());
}

TEST_F(TraversalRobustnessTest, RootErrorsDistinguishMissingFileAndLockedParent) {
    const auto noopCallback = [](const fs::directory_entry&) {
        return utils::TraversalControl::Continue;
    };

    auto missingRes = utils::traverseDirectory(testDir / "does_not_exist", noopCallback);
    ASSERT_FALSE(missingRes.has_value());
    EXPECT_EQ(missingRes.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    const fs::path regularFile = testDir / "plain_file.txt";
    ASSERT_TRUE(utils::writeTextFile(regularFile, "not a folder").has_value());

    auto fileRes = utils::traverseDirectory(regularFile, noopCallback);
    ASSERT_FALSE(fileRes.has_value());
    EXPECT_EQ(fileRes.error(), utils::make_error_code(utils::UtilsError::notADirectory));

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root.";
    }

    const fs::path lockedParent = testDir / "locked_parent";
    const fs::path childDir = lockedParent / "child_dir";
    ASSERT_TRUE(fs::create_directories(childDir));
    ScopedPermissionsGuard lockGuard(lockedParent, fs::perms::none);

    auto lockedRes = utils::traverseDirectory(childDir, noopCallback);
    ASSERT_FALSE(lockedRes.has_value());
    EXPECT_EQ(lockedRes.error(), std::errc::permission_denied);
    EXPECT_NE(lockedRes.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    auto listLockedRes = utils::listDirectory(childDir);
    ASSERT_FALSE(listLockedRes.has_value());
    EXPECT_EQ(listLockedRes.error(), std::errc::permission_denied);
}

TEST_F(TraversalRobustnessTest, RejectsInvalidMaxDepthAndEmptyCallback) {
    const fs::path root = testDir / "invalid_options_root";
    ASSERT_TRUE(fs::create_directory(root));
    ASSERT_TRUE(utils::writeTextFile(root / "file.txt", "x").has_value());

    bool callbackInvoked = false;
    utils::TraversalOptions badDepthOpts;
    badDepthOpts.maxDepth = -2;

    auto badDepthRes = utils::traverseDirectory(root, [&](const fs::directory_entry&) {
        callbackInvoked = true;
        return utils::TraversalControl::Continue;
    }, badDepthOpts);
    ASSERT_FALSE(badDepthRes.has_value());
    EXPECT_EQ(badDepthRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    EXPECT_FALSE(callbackInvoked);

    utils::TraversalCallback emptyCallback;
    auto emptyCbRes = utils::traverseDirectory(root, emptyCallback);
    ASSERT_FALSE(emptyCbRes.has_value());
    EXPECT_EQ(emptyCbRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST_F(TraversalRobustnessTest, UnreadableSubfolderReturnsPermissionErrorWithoutThrowing) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root.";
    }

    const fs::path root = testDir / "unreadable_sub_root";
    const fs::path lockedSub = root / "locked_sub";
    ASSERT_TRUE(fs::create_directories(lockedSub));
    ASSERT_TRUE(utils::writeTextFile(lockedSub / "hidden.txt", "secret").has_value());
    ScopedPermissionsGuard lockGuard(lockedSub, fs::perms::none);

    utils::TraversalOptions opts;
    opts.recursive = true;
    auto res = utils::traverseDirectory(root, [](const fs::directory_entry&) {
        return utils::TraversalControl::Continue;
    }, opts);
    ASSERT_FALSE(res.has_value());
    EXPECT_EQ(res.error(), std::errc::permission_denied);
}

TEST_F(TraversalRobustnessTest, FolderRemovedDuringWalkIsSkipped) {
    const fs::path root = testDir / "vanishing_root";
    const fs::path first = root / "a";
    const fs::path second = root / "b";
    for (const bool followLinks : {false, true}) {
        ASSERT_TRUE(fs::create_directories(first));
        ASSERT_TRUE(fs::create_directories(second));
        ASSERT_TRUE(utils::writeTextFile(root / "file.txt", "x").has_value());

        bool fileVisited = false;
        utils::TraversalOptions opts;
        opts.followSymlinks = followLinks;
        auto res = utils::traverseDirectory(root, [&](const fs::directory_entry& entry) {
            fileVisited |= entry.path().filename() == "file.txt";
            fs::remove(first);
            fs::remove(second);
            return utils::TraversalControl::Continue;
        }, opts);
        EXPECT_TRUE(res.has_value()) << res.error().message();
        EXPECT_TRUE(fileVisited);
    }
}

namespace {

class ScopedUmask {
public:
    explicit ScopedUmask(mode_t mask) noexcept : previousMask(::umask(mask)) {}
    ~ScopedUmask() { ::umask(previousMask); }

    ScopedUmask(const ScopedUmask&) = delete;
    ScopedUmask& operator=(const ScopedUmask&) = delete;
    ScopedUmask(ScopedUmask&&) = delete;
    ScopedUmask& operator=(ScopedUmask&&) = delete;

private:
    mode_t previousMask;
};

} // namespace

class TemporaryPathTest : public TempDirTest {
protected:
    fs::path tmpRoot;
    std::optional<std::string> savedTmpDir;

    void SetUp() override {
        TempDirTest::SetUp();
        tmpRoot = testDir / "tmpdir";
        ASSERT_TRUE(fs::create_directory(tmpRoot));
        if (const char* current = std::getenv("TMPDIR"); current != nullptr) {
            savedTmpDir = current;
        }
        ASSERT_EQ(::setenv("TMPDIR", tmpRoot.c_str(), 1), 0);
    }

    void TearDown() override {
        if (savedTmpDir.has_value()) {
            ::setenv("TMPDIR", savedTmpDir->c_str(), 1);
        } else {
            ::unsetenv("TMPDIR");
        }
        TempDirTest::TearDown();
    }
};

TEST_F(TemporaryPathTest, RejectsSeparatorsAndNulInFilePrefixAndSuffix) {
    const fs::path nested = tmpRoot / "sub";
    ASSERT_TRUE(fs::create_directory(nested));

    const std::string absPrefix = (testDir / "abs_escape_").string();
    const std::string nulPrefix("pre\0fix", 7);
    const std::string singleNul("\0", 1);
    const std::array<std::string_view, 6> badPrefixes = {
        "../escape_",
        "sub/nested_",
        absPrefix,
        "/",
        nulPrefix,
        singleNul,
    };
    for (const std::string_view badPrefix : badPrefixes) {
        auto res = utils::createTemporaryFile(badPrefix, ".tmp");
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    }

    const std::string nulSuffix(".tmp\0extra", 10);
    const std::array<std::string_view, 5> badSuffixes = {
        "/suf",
        "sub/suf",
        "../suf",
        nulSuffix,
        singleNul,
    };
    for (const std::string_view badSuffix : badSuffixes) {
        auto res = utils::createTemporaryFile("ok_", badSuffix);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    }

    EXPECT_EQ(countDirectoryEntries(nested), 0U);
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 1U);
    EXPECT_EQ(countDirectoryEntries(testDir), 1U);

    ASSERT_TRUE(fs::remove(nested));
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 0U);
}

TEST_F(TemporaryPathTest, RejectsSeparatorsAndNulInDirectoryPrefix) {
    const fs::path nested = tmpRoot / "sub";
    ASSERT_TRUE(fs::create_directory(nested));

    const std::string absPrefix = (testDir / "abs_dir_escape_").string();
    const std::string nulPrefix("dir\0pre", 7);
    const std::string singleNul("\0", 1);
    const std::array<std::string_view, 6> badPrefixes = {
        "../escape_",
        "sub/nested_",
        absPrefix,
        "/",
        nulPrefix,
        singleNul,
    };
    for (const std::string_view badPrefix : badPrefixes) {
        auto res = utils::createTemporaryDirectory(badPrefix);
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    }

    EXPECT_EQ(countDirectoryEntries(nested), 0U);
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 1U);
    EXPECT_EQ(countDirectoryEntries(testDir), 1U);

    ASSERT_TRUE(fs::remove(nested));
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 0U);
}

TEST_F(TemporaryPathTest, CreatesPrivateFileWithMode0600InsideTempDir) {
    const ScopedUmask umaskGuard(testUmask);

    auto res = utils::createTemporaryFile("priv_", ".dat");
    ASSERT_TRUE(res.has_value()) << res.error().message();

    EXPECT_EQ(res->parent_path(), tmpRoot);
    const std::string name = res->filename().string();
    EXPECT_TRUE(name.starts_with("priv_"));
    EXPECT_TRUE(name.ends_with(".dat"));

    struct stat st {};
    ASSERT_EQ(::lstat(res->c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    EXPECT_EQ(st.st_mode & modeMask, expectedTempFileMode);

    ASSERT_TRUE(fs::remove(*res));
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 0U);
}

TEST_F(TemporaryPathTest, CreatesPrivateDirectoryWithMode0700InsideTempDir) {
    const ScopedUmask umaskGuard(testUmask);

    auto res = utils::createTemporaryDirectory("priv_dir_");
    ASSERT_TRUE(res.has_value()) << res.error().message();

    EXPECT_EQ(res->parent_path(), tmpRoot);
    const std::string name = res->filename().string();
    EXPECT_TRUE(name.starts_with("priv_dir_"));

    struct stat st {};
    ASSERT_EQ(::lstat(res->c_str(), &st), 0);
    EXPECT_TRUE(S_ISDIR(st.st_mode));
    EXPECT_EQ(st.st_mode & modeMask, expectedTempDirMode);

    ASSERT_TRUE(fs::remove(*res));
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 0U);
}

TEST_F(TemporaryPathTest, RepeatedCallsWithSamePrefixReturnDistinctNames) {
    auto file1 = utils::createTemporaryFile("dup_", ".tmp");
    ASSERT_TRUE(file1.has_value()) << file1.error().message();
    auto file2 = utils::createTemporaryFile("dup_", ".tmp");
    ASSERT_TRUE(file2.has_value()) << file2.error().message();

    EXPECT_NE(*file1, *file2);
    EXPECT_EQ(file1->parent_path(), tmpRoot);
    EXPECT_EQ(file2->parent_path(), tmpRoot);
    EXPECT_TRUE(fs::is_regular_file(*file1));
    EXPECT_TRUE(fs::is_regular_file(*file2));

    auto dir1 = utils::createTemporaryDirectory("dup_dir_");
    ASSERT_TRUE(dir1.has_value()) << dir1.error().message();
    auto dir2 = utils::createTemporaryDirectory("dup_dir_");
    ASSERT_TRUE(dir2.has_value()) << dir2.error().message();

    EXPECT_NE(*dir1, *dir2);
    EXPECT_EQ(dir1->parent_path(), tmpRoot);
    EXPECT_EQ(dir2->parent_path(), tmpRoot);
    EXPECT_TRUE(fs::is_directory(*dir1));
    EXPECT_TRUE(fs::is_directory(*dir2));

    ASSERT_TRUE(fs::remove(*file1));
    ASSERT_TRUE(fs::remove(*file2));
    ASSERT_TRUE(fs::remove(*dir1));
    ASSERT_TRUE(fs::remove(*dir2));
    EXPECT_EQ(countDirectoryEntries(tmpRoot), 0U);
}

TEST_F(TemporaryPathTest, FailsWhenTempDirectoryIsMissingOrNotADirectory) {
    const fs::path missingTmp = testDir / "missing_tmp";
    ASSERT_EQ(::setenv("TMPDIR", missingTmp.c_str(), 1), 0);

    auto missingFileRes = utils::createTemporaryFile("p_", ".tmp");
    ASSERT_FALSE(missingFileRes.has_value());
    EXPECT_EQ(missingFileRes.error(), std::errc::no_such_file_or_directory);

    auto missingDirRes = utils::createTemporaryDirectory("p_");
    ASSERT_FALSE(missingDirRes.has_value());
    EXPECT_EQ(missingDirRes.error(), std::errc::no_such_file_or_directory);

    const fs::path fileTmp = testDir / "not_a_dir";
    ASSERT_TRUE(utils::writeTextFile(fileTmp, "x").has_value());
    ASSERT_EQ(::setenv("TMPDIR", fileTmp.c_str(), 1), 0);

    auto notDirFileRes = utils::createTemporaryFile("p_", ".tmp");
    ASSERT_FALSE(notDirFileRes.has_value());
    EXPECT_EQ(notDirFileRes.error(), std::errc::not_a_directory);

    auto notDirDirRes = utils::createTemporaryDirectory("p_");
    ASSERT_FALSE(notDirDirRes.has_value());
    EXPECT_EQ(notDirDirRes.error(), std::errc::not_a_directory);

    EXPECT_EQ(countDirectoryEntries(tmpRoot), 0U);
}
