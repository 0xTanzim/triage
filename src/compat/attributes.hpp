#pragma once


#if defined(__clang__)
  #define TRIAGE_LIFETIMEBOUND [[clang::lifetimebound]]
#elif defined(_MSC_VER)
  #define TRIAGE_LIFETIMEBOUND [[msvc::lifetimebound]]
#else
  #define TRIAGE_LIFETIMEBOUND
#endif

#if defined(_MSC_VER)
  #define TRIAGE_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
  #define TRIAGE_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif
