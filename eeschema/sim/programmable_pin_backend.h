/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
typedef struct CA_PROGRAMMABLE_PIN_BACKEND
{
    unsigned version;
    void* user;
    double (*drive)(void*, unsigned, double); // v2: 0..4 digital, 5 + normalized analog level.
} CA_PROGRAMMABLE_PIN_BACKEND;
