#pragma once
#include <stdint.h>

// Arduino may inject .ino function prototypes immediately after the includes,
// before the local type definitions in the sketch. Declare these types here
// so even injected prototypes have valid C++ types. Their complete definitions
// and implementations remain in TamaPoke.ino, unchanged.
struct AdventureButton;
struct ChallengeRoute;
struct DigiSpriteCacheEntry;
