// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

namespace liquidframes {

struct RunningProcess {
    int pid = 0;
    std::string name;
    bool wine = false;
};

std::vector<RunningProcess> listUserProcesses();

}
