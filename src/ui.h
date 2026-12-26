#pragma once
// What the program says, in the user's language: each text stands in the code in Thai and in English.

#include <QString>

#include <atomic>

inline std::atomic<bool> g_english{false};

inline QString ui(const char *thai, const char *english) { return QString::fromUtf8(g_english ? english : thai); }
