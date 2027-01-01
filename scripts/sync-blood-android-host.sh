#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UPSTREAM="$ROOT/vendor/blood/pkg/ui"
DEST="$ROOT/app"

test -f "$UPSTREAM/android/AndroidApp.h" || {
  echo "Blood submodule is missing. Run: git submodule update --init --recursive" >&2
  exit 1
}

mkdir -p "$DEST/android/host" "$DEST/mac"
cp "$UPSTREAM/android/AndroidApp.h" "$DEST/android/AndroidApp.h"
cp "$UPSTREAM/ui_host_abi.h" "$DEST/ui_host_abi.h"
cp "$UPSTREAM/ui_host_abi_gen.h" "$DEST/ui_host_abi_gen.h"
cp "$UPSTREAM/ui_clips.h" "$DEST/ui_clips.h"
cp "$UPSTREAM/ui_icons.h" "$DEST/ui_icons.h"
cp "$UPSTREAM/ui_ime.h" "$DEST/ui_ime.h"
cp "$UPSTREAM/mac/ui_types.h" "$DEST/mac/ui_types.h"

for file in \
  android_renderer.h bootstrap_android.c font_assets.h image_store.h \
  native_activity.c shaders_card_spv.h shaders_spv.h shaders_text_spv.h \
  text_android.c text_android.h text_atlas_android.c text_atlas_android.h \
  vulkan_android.c vulkan_android.h vulkan_text_android.c vulkan_text_android.h; do
  cp "$UPSTREAM/android/host/$file" "$DEST/android/host/$file"
done

mkdir -p "$DEST/android/host/shaders"
for file in card.frag card.vert quad.frag quad.vert text.frag text.vert; do
  cp "$UPSTREAM/android/host/shaders/$file" "$DEST/android/host/shaders/$file"
done

echo "Synced Blood Android NativeActivity/Vulkan host from pinned submodule."
