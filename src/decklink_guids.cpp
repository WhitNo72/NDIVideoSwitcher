// Defines the DeckLink COM interface IDs. The MIDL-generated DeckLinkAPI_i.c is plain C, but the current
// MSVC (VS 2026) pulls C++ standard headers in through the Windows headers it includes. Those headers must
// not be first seen inside the file's own extern "C" block, so they are included here first, as C++.
#ifdef HAVE_DECKLINK
#include <windows.h>
#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <type_traits>
#include "DeckLinkAPI_i.c"
#endif
