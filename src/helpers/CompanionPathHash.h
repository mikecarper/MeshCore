#pragma once

// A shared Cascade build requests three-byte repeater hops. Companions
// keep their two-byte default unless the Companion override is supplied.
#if defined(DEFAULT_PATH_HASH_MODE) && (DEFAULT_PATH_HASH_MODE < 0 || DEFAULT_PATH_HASH_MODE > 2)
#error "DEFAULT_PATH_HASH_MODE must be 0, 1 or 2"
#endif
#ifndef DEFAULT_COMPANION_PATH_HASH_MODE
  #if defined(CASCADE_PROFILE) && CASCADE_PROFILE
    #define DEFAULT_COMPANION_PATH_HASH_MODE 1
  #elif defined(DEFAULT_PATH_HASH_MODE)
    #define DEFAULT_COMPANION_PATH_HASH_MODE DEFAULT_PATH_HASH_MODE
  #else
    #define DEFAULT_COMPANION_PATH_HASH_MODE 0
  #endif
#endif
#if DEFAULT_COMPANION_PATH_HASH_MODE < 0 || DEFAULT_COMPANION_PATH_HASH_MODE > 2
#error "DEFAULT_COMPANION_PATH_HASH_MODE must be 0, 1 or 2"
#endif
