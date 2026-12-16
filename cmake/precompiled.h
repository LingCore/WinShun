// What nearly every source reads, precompiled (Precompile.cmake). Sources include what they use all the
// same. Not for sources to include.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <QtCore>

#include <windows.h>
#include <dbt.h> // these two write "far" themselves, so ahead of what follows
#include <mmsystem.h>

// Windows keeps these from 16-bit days as macros for nothing, so that "const int far = 3;" does not
// compile: sources without windows.h of their own use them as names. Its headers write FAR and NEAR.
#undef near
#undef far
#undef NEAR
#undef FAR
#define NEAR
#define FAR
