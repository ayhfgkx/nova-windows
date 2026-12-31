#pragma once

#include <d2d1.h>
#include <nova_ui.h>

// Private Windows ABI. The renderer never receives candidate text or hit data.
// The client owns COM initialization, the D2D draw pass and the text layout.
namespace nova_skin {

inline constexpr UINT kVersion = 5;

struct Insets {
  float left, top, right, bottom;
};

// Logical pixels relative to the original nova-ui content origin.
struct Layout {
  Insets extra;
  D2D1_RECT_F frame;
  unsigned int replaces = 0;
};

// Resolve NovaSkinGetApi(kVersion) once. Keep the DLL loaded until close.
// Open may run on a COM worker. Its result owns only CPU data and can be
// handed off once to a view. From the first arrange onwards, including close,
// use that view's rendering thread. No input pointers are retained after
// arrange. Paint uses the last successful arrangement and the transform
// supplied by the client. On failure use the base theme.
struct Api {
  void*(WINAPI* open)(const wchar_t* theme_path);
  void(WINAPI* close)(void* handle);
  BOOL(WINAPI* arrange)
  (void* handle,
   const NovaUIRegions* regions,
   const NovaUIChipRegion* chips,
   int chip_count,
   Layout* result);
  BOOL(WINAPI* paint)(void* handle, ID2D1RenderTarget* target, int z_layer);
};

using GetApi = const Api*(WINAPI*)(UINT version);

}  // namespace nova_skin
