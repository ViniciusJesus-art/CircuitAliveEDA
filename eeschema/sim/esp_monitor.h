/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <functional>
#include <string>
namespace CIRCUITALIVE {int RunEspMonitor(const std::function<bool(const std::string&)>& validPort);}
