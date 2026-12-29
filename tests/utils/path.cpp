// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/path.h"
#include <filesystem>
#include <string>

using namespace process_analyzer;

namespace fs = std::filesystem;

TEST(PathCoreTest, HasEmbeddedNul) {
    EXPECT_FALSE(utils::hasEmbeddedNul(fs::path("")));
    EXPECT_FALSE(utils::hasEmbeddedNul(fs::path("/tmp/normal/file.txt")));

    std::string middle = "report";
    middle.push_back('\0');
    middle.append(".old");
    EXPECT_TRUE(utils::hasEmbeddedNul(fs::path(middle)));

    std::string leading(1, '\0');
    leading.append("name");
    EXPECT_TRUE(utils::hasEmbeddedNul(fs::path(leading)));

    std::string trailing = "name";
    trailing.push_back('\0');
    EXPECT_TRUE(utils::hasEmbeddedNul(fs::path(trailing)));
}