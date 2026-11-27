// The release version; package.py names the package after it.
#pragma once
#define VOSTOK_VERSION "1.4.0"
// Two steps, so the macro argument is expanded before L is glued on.
#define VOSTOK_WIDE2(text) L##text
#define VOSTOK_WIDE(text) VOSTOK_WIDE2(text)
#define VOSTOK_VERSION_W VOSTOK_WIDE(VOSTOK_VERSION)
