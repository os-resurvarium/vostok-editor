// The release version, the one source of it: package.py names the package after it, resources/vostok.rc stamps the exe.
#pragma once
#define VOSTOK_VERSION_MAJOR 1
#define VOSTOK_VERSION_MINOR 4
#define VOSTOK_VERSION_PATCH 2
#define VOSTOK_TEXT2(value) #value
#define VOSTOK_TEXT(value) VOSTOK_TEXT2(value)
#define VOSTOK_VERSION \
    VOSTOK_TEXT(VOSTOK_VERSION_MAJOR) "." VOSTOK_TEXT(VOSTOK_VERSION_MINOR) "." VOSTOK_TEXT(VOSTOK_VERSION_PATCH)
// Two steps, so the macro argument is expanded before L is glued on.
#define VOSTOK_WIDE2(text) L##text
#define VOSTOK_WIDE(text) VOSTOK_WIDE2(text)
#define VOSTOK_VERSION_W VOSTOK_WIDE(VOSTOK_VERSION)
