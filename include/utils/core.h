// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef INCLUDE_UTILS_CORE_H
#define INCLUDE_UTILS_CORE_H

// This header aggregates all utility headers except utils/scoped_fd.h for backward compatibility.
// New code should prefer including specific headers.

#include "utils/types.h"
#include "utils/file.h"
#include "utils/filesystem_attributes.h"
#include "utils/filesystem_operations.h"
#include "utils/path.h"
#include "utils/string.h"
#include "utils/system.h"
#include "utils/time.h"

#endif // INCLUDE_UTILS_CORE_H
