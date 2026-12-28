/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <memory>
#include <string>
namespace CIRCUITALIVE
{
// Private, bounded child transport. Each MCU owns its CPU/ROM globals in a
// separate process. No shell, public port, SDK process or network backend.
class ESP_PROCESS
{
public:
    ESP_PROCESS();
    ~ESP_PROCESS();
    std::string Exchange( const std::string& request );

private:
    struct IMPL;
    std::unique_ptr<IMPL> m_impl;
};
} // namespace CIRCUITALIVE
