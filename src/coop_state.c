#include "coop_state.h"
#include <string.h>

// Bounds-checked byte writers/readers for the position packet.
typedef struct Wr { uint8 *p, *end; bool overflow; } Wr;
static void W8(Wr *w, uint8 v) {
  if (w->p < w->end) *w->p++ = v; else w->overflow = true;
}
static void W16(Wr *w, uint16 v) {
  if (w->end - w->p >= 2) { memcpy(w->p, &v, 2); w->p += 2; } else w->overflow = true;
}
static void W32(Wr *w, uint32 v) {
  if (w->end - w->p >= 4) { memcpy(w->p, &v, 4); w->p += 4; } else w->overflow = true;
}
static void WBytes(Wr *w, const void *src, size_t n) {
  if ((size_t)(w->end - w->p) >= n) { memcpy(w->p, src, n); w->p += n; } else w->overflow = true;
}

typedef struct Rd { const uint8 *p, *end; } Rd;
static bool R8(Rd *r, uint8 *v) {
  if (r->end - r->p < 1) return false;
  *v = *r->p++;
  return true;
}
static bool R16(Rd *r, uint16 *v) {
  if (r->end - r->p < 2) return false;
  memcpy(v, r->p, 2);
  r->p += 2;
  return true;
}
static bool R32(Rd *r, uint32 *v) {
  if (r->end - r->p < 4) return false;
  memcpy(v, r->p, 4);
  r->p += 4;
  return true;
}
static bool RBytes(Rd *r, void *dst, size_t n) {
  if ((size_t)(r->end - r->p) < n) return false;
  memcpy(dst, r->p, n);
  r->p += n;
  return true;
}

// Repeated words compress empty glyphs and the flat areas of the BG3 map.
static int WordRun(const uint16 *words, int count) {
  int n = 1;
  while (n < count && n < 128 && words[n] == words[0])
    n++;
  return n;
}

static void WriteDialogueWords(Wr *w, const uint16 *words, int count) {
  while (count) {
    int n = WordRun(words, count);
    if (n >= 3) {
      W8(w, 0x80 | (n - 1));
      W16(w, *words);
    } else {
      while (n < count && n < 128 && WordRun(words + n, count - n) < 3)
        n++;
      W8(w, n - 1);
      WBytes(w, words, n * sizeof(*words));
    }
    words += n;
    count -= n;
  }
}

static bool ReadDialogueWords(Rd *r, uint16 *words, int count) {
  while (count) {
    uint8 token;
    if (!R8(r, &token))
      return false;
    int n = (token & 0x7f) + 1;
    if (n > count)
      return false;
    if (token & 0x80) {
      uint16 value;
      if (!R16(r, &value))
        return false;
      for (int i = 0; i < n; i++)
        words[i] = value;
    } else if (!RBytes(r, words, n * sizeof(*words))) {
      return false;
    }
    words += n;
    count -= n;
  }
  return true;
}

static void WriteLinkPose(Wr *w, const CoopLinkPose *p) {
  W16(w, p->world_x);
  W16(w, p->world_y);
  W8(w, p->action);
  W8(w, p->count);
  for (int i = 0; i < kCoop_MaxLinkSprites; i++) {
    W8(w, p->x[i]);
    W8(w, p->y[i]);
    W8(w, p->chr[i]);
    W8(w, p->attr[i]);
    W8(w, p->ext[i]);
  }
  W16(w, p->graphics_index);
  W16(w, p->var1);
  W16(w, p->var2);
  W8(w, p->var3);
  W8(w, p->var4);
  W8(w, p->var5);
  W8(w, p->pushed_blocks_index);
  W16(w, p->var6);
  W16(w, p->var7);
  W16(w, p->travel_bird);
}

static bool ReadLinkPose(Rd *r, CoopLinkPose *p) {
  bool ok = R16(r, &p->world_x);
  ok &= R16(r, &p->world_y);
  ok &= R8(r, &p->action);
  ok &= R8(r, &p->count);
  for (int i = 0; i < kCoop_MaxLinkSprites && ok; i++) {
    ok &= R8(r, &p->x[i]);
    ok &= R8(r, &p->y[i]);
    ok &= R8(r, &p->chr[i]);
    ok &= R8(r, &p->attr[i]);
    ok &= R8(r, &p->ext[i]);
  }
  if (p->count > kCoop_MaxLinkSprites)
    return false;
  ok &= R16(r, &p->graphics_index);
  ok &= R16(r, &p->var1);
  ok &= R16(r, &p->var2);
  ok &= R8(r, &p->var3);
  ok &= R8(r, &p->var4);
  ok &= R8(r, &p->var5);
  ok &= R8(r, &p->pushed_blocks_index);
  ok &= R16(r, &p->var6);
  ok &= R16(r, &p->var7);
  ok &= R16(r, &p->travel_bird);
  return ok;
}

static bool IsSpecialOverworld(const CoopRoomCtx *c) {
  return (c->module == 9 || c->module == 11) && c->room >= 0x80;
}

static void WriteRoomCtx(Wr *w, const CoopRoomCtx *c) {
  W16(w, c->room);
  W8(w, c->module);
  W8(w, c->submodule);
  W8(w, c->floor);
  W8(w, c->palace);
  W8(w, c->main_theme);
  W8(w, c->quadrant_size);
  W8(w, c->doorway);
  W8(w, c->flags);
  W8(w, c->palette_swap);
  W8(w, c->hud_pal);
  W8(w, c->entrance);
  W16(w, c->entrance_pos);
  if (IsSpecialOverworld(c)) {
    W8(w, c->special_exit);
    WBytes(w, c->sprite_packs, sizeof(c->sprite_packs));
  }
  uint8 n = c->patch_count > kCoop_MaxRoomPatches ? kCoop_MaxRoomPatches : c->patch_count;
  W8(w, n);
  for (int i = 0; i < n; i++) {
    W16(w, c->patch_addr[i]);
    W16(w, c->patch_value[i]);
  }
}

static bool ReadRoomCtx(Rd *r, CoopRoomCtx *c) {
  bool ok = R16(r, &c->room);
  ok &= R8(r, &c->module);
  ok &= R8(r, &c->submodule);
  ok &= R8(r, &c->floor);
  ok &= R8(r, &c->palace);
  ok &= R8(r, &c->main_theme);
  ok &= R8(r, &c->quadrant_size);
  ok &= R8(r, &c->doorway);
  ok &= R8(r, &c->flags);
  ok &= R8(r, &c->palette_swap);
  ok &= R8(r, &c->hud_pal);
  ok &= R8(r, &c->entrance);
  ok &= R16(r, &c->entrance_pos);
  if (ok && IsSpecialOverworld(c)) {
    ok &= R8(r, &c->special_exit);
    ok &= RBytes(r, c->sprite_packs, sizeof(c->sprite_packs));
    if (!ok || c->special_exit >= 16)
      return false;
    // Gameplay packs use the 64-tile sheets, ending before the large intro sheets.
    for (size_t i = 0; i < countof(c->sprite_packs); i++) {
      if (c->sprite_packs[i] >= 103)
        return false;
    }
  }
  ok &= R8(r, &c->patch_count);
  if (c->patch_count > kCoop_MaxRoomPatches)
    return false;
  for (int i = 0; i < c->patch_count && ok; i++) {
    ok &= R16(r, &c->patch_addr[i]);
    ok &= R16(r, &c->patch_value[i]);
  }
  return ok;
}

int CoopPos_Encode(const CoopPos *in, uint8 *out, int cap) {
  Wr w = { out, out + cap, false };
  W32(&w, in->seq);
  W32(&w, in->available_items);
  W32(&w, in->dungeon_rooms);
  WBytes(&w, in->guest_slots, sizeof(in->guest_slots));
  W8(&w, in->loadout_ack);
  W16(&w, in->guest_hud_addr);
  if (in->guest_hud_addr)
    WBytes(&w, in->guest_item_tiles, sizeof(in->guest_item_tiles));
  W8(&w, in->menu_flags);
  W8(&w, in->palace);
  W8(&w, (uint8)in->floor);
  W8(&w, in->module);
  W8(&w, in->submodule);
  W16(&w, in->room);
  W8(&w, in->overlay_id);
  W8(&w, in->tm);
  W8(&w, in->ts);
  W8(&w, in->bgmode);
  W8(&w, in->mosaic);
  W8(&w, in->inidisp);
  W8(&w, in->cgwsel);
  W8(&w, in->cgadsub);
  WBytes(&w, in->coldata, sizeof(in->coldata));
  WBytes(&w, in->windows, sizeof(in->windows));
  W8(&w, in->tmw);
  W8(&w, in->tsw);
  WBytes(&w, in->sc, sizeof(in->sc));
  W8(&w, in->world_map_zoom);
  if (in->world_map_zoom) {
    W16(&w, in->world_map_x);
    W16(&w, in->world_map_y);
  }
  W8(&w, in->anim_pack);
  W8(&w, in->anim_phase);
  W16(&w, (uint16)in->bg1h);
  W16(&w, (uint16)in->bg1v);
  W16(&w, (uint16)in->bg2h);
  W16(&w, (uint16)in->bg2v);
  W16(&w, (uint16)in->bg3h);
  W16(&w, (uint16)in->bg3v);
  W8(&w, in->extra_left);
  W8(&w, in->extra_right);
  W8(&w, in->extra_bottom);
  WriteLinkPose(&w, &in->host);
  WriteLinkPose(&w, &in->guest);
  W8(&w, in->host_oam_base);
  {
    uint8 no = in->oam_count > kCoop_MaxOamSprites ? kCoop_MaxOamSprites : in->oam_count;
    W8(&w, no);
    for (int i = 0; i < no; i++) {
      W8(&w, in->oam_slot[i]);
      W8(&w, in->oam_x[i]);
      W8(&w, in->oam_y[i]);
      W8(&w, in->oam_chr[i]);
      W8(&w, in->oam_attr[i]);
      W8(&w, in->oam_ext[i]);
    }
  }
  W16(&w, in->audio.bank_revision);
  W16(&w, in->audio.music_revision);
  W16(&w, in->audio.ambient_revision);
  W8(&w, in->audio.bank);
  W8(&w, in->audio.track);
  W8(&w, in->audio.music_mode);
  W8(&w, in->audio.ambient);
  W8(&w, in->audio.area);
  W8(&w, in->audio.entrance);
  W8(&w, in->audio.sfx1);
  W8(&w, in->audio.sfx2);
  uint8 np = in->tile_patch_count > kCoop_MaxTilePatches ? kCoop_MaxTilePatches : in->tile_patch_count;
  W8(&w, np);
  for (int i = 0; i < np; i++) {
    W16(&w, in->tile_patch_addr[i]);
    W16(&w, in->tile_patch_value[i]);
  }
  W8(&w, in->has_palette);
  if (in->has_palette)
    WBytes(&w, in->palette, sizeof(in->palette));
  W8(&w, in->has_room_ctx);
  if (in->has_room_ctx)
    WriteRoomCtx(&w, &in->room_ctx);
  W8(&w, in->dialogue_update);
  if (in->dialogue_update != kCoopDialogue_None)
    WriteDialogueWords(&w, in->dialogue_map, kCoop_DialogueMapWords);
  if (in->dialogue_update == kCoopDialogue_Show || in->dialogue_update == kCoopDialogue_GameOver)
    WriteDialogueWords(&w, in->dialogue_glyphs, kCoop_DialogueGlyphWords);
  if (in->dialogue_update == kCoopDialogue_GameOver)
    WriteDialogueWords(&w, in->game_over_font, kCoop_GameOverFontWords);
  W8(&w, in->has_game_over_obj);
  if (in->has_game_over_obj)
    WriteDialogueWords(&w, in->game_over_obj, kCoop_GameOverObjWords);
  W8(&w, in->has_iris);
  if (in->has_iris)
    WriteDialogueWords(&w, in->iris, kCoop_IrisLines);
  return w.overflow ? -1 : (int)(w.p - out);
}

int CoopPos_Decode(const uint8 *in, int len, CoopPos *out) {
  Rd r = { in, in + len };
  bool ok = true;
  uint16 t16 = 0;
  ok &= R32(&r, &out->seq);
  ok &= R32(&r, &out->available_items);
  ok &= R32(&r, &out->dungeon_rooms);
  ok &= RBytes(&r, out->guest_slots, sizeof(out->guest_slots));
  ok &= R8(&r, &out->loadout_ack);
  ok &= R16(&r, &out->guest_hud_addr);
  if (ok && out->guest_hud_addr)
    ok &= RBytes(&r, out->guest_item_tiles, sizeof(out->guest_item_tiles));
  ok &= R8(&r, &out->menu_flags);
  ok &= R8(&r, &out->palace);
  uint8 floor = 0;
  ok &= R8(&r, &floor);
  out->floor = (int8)floor;
  ok &= R8(&r, &out->module);
  ok &= R8(&r, &out->submodule);
  ok &= R16(&r, &out->room);
  ok &= R8(&r, &out->overlay_id);
  ok &= R8(&r, &out->tm);
  ok &= R8(&r, &out->ts);
  ok &= R8(&r, &out->bgmode);
  ok &= R8(&r, &out->mosaic);
  ok &= R8(&r, &out->inidisp);
  ok &= R8(&r, &out->cgwsel);
  ok &= R8(&r, &out->cgadsub);
  ok &= RBytes(&r, out->coldata, sizeof(out->coldata));
  ok &= RBytes(&r, out->windows, sizeof(out->windows));
  ok &= R8(&r, &out->tmw);
  ok &= R8(&r, &out->tsw);
  ok &= RBytes(&r, out->sc, sizeof(out->sc));
  if (!ok || !R8(&r, &out->world_map_zoom) || out->world_map_zoom > 2)
    return -1;
  out->world_map_x = out->world_map_y = 0;
  if (out->world_map_zoom) {
    ok &= R16(&r, &out->world_map_x);
    ok &= R16(&r, &out->world_map_y);
  }
  ok &= R8(&r, &out->anim_pack);
  ok &= R8(&r, &out->anim_phase);
  ok &= R16(&r, &t16); out->bg1h = (int16)t16;
  ok &= R16(&r, &t16); out->bg1v = (int16)t16;
  ok &= R16(&r, &t16); out->bg2h = (int16)t16;
  ok &= R16(&r, &t16); out->bg2v = (int16)t16;
  ok &= R16(&r, &t16);
  out->bg3h = (int16)t16;
  ok &= R16(&r, &t16);
  out->bg3v = (int16)t16;
  ok &= R8(&r, &out->extra_left);
  ok &= R8(&r, &out->extra_right);
  ok &= R8(&r, &out->extra_bottom);
  ok &= ReadLinkPose(&r, &out->host);
  ok &= ReadLinkPose(&r, &out->guest);
  ok &= R8(&r, &out->host_oam_base);
  ok &= R8(&r, &out->oam_count);
  if (out->oam_count > kCoop_MaxOamSprites)
    return -1;
  for (int i = 0; i < out->oam_count && ok; i++) {
    ok &= R8(&r, &out->oam_slot[i]);
    ok &= R8(&r, &out->oam_x[i]);
    ok &= R8(&r, &out->oam_y[i]);
    ok &= R8(&r, &out->oam_chr[i]);
    ok &= R8(&r, &out->oam_attr[i]);
    ok &= R8(&r, &out->oam_ext[i]);
  }
  ok &= R16(&r, &out->audio.bank_revision);
  ok &= R16(&r, &out->audio.music_revision);
  ok &= R16(&r, &out->audio.ambient_revision);
  ok &= R8(&r, &out->audio.bank);
  ok &= R8(&r, &out->audio.track);
  ok &= R8(&r, &out->audio.music_mode);
  ok &= R8(&r, &out->audio.ambient);
  ok &= R8(&r, &out->audio.area);
  ok &= R8(&r, &out->audio.entrance);
  ok &= R8(&r, &out->audio.sfx1);
  ok &= R8(&r, &out->audio.sfx2);
  if (out->audio.bank >= kCoopAudioBank_Count ||
      out->audio.track >= 0xf0 ||
      (out->audio.music_mode && (out->audio.music_mode < 0xf0 || out->audio.music_mode > 0xf3)))
    return -1;
  ok &= R8(&r, &out->tile_patch_count);
  if (out->tile_patch_count > kCoop_MaxTilePatches)
    return -1;
  for (int i = 0; i < out->tile_patch_count && ok; i++) {
    ok &= R16(&r, &out->tile_patch_addr[i]);
    ok &= R16(&r, &out->tile_patch_value[i]);
  }
  if (!ok || !R8(&r, &out->has_palette))
    return -1;
  if (out->has_palette && !RBytes(&r, out->palette, sizeof(out->palette)))
    return -1;
  ok = R8(&r, &out->has_room_ctx);
  if (!ok)
    return -1;
  if (out->has_room_ctx && !ReadRoomCtx(&r, &out->room_ctx))
    return -1;
  if (!R8(&r, &out->dialogue_update) || out->dialogue_update > kCoopDialogue_GameOver)
    return -1;
  if (out->dialogue_update != kCoopDialogue_None &&
      !ReadDialogueWords(&r, out->dialogue_map, kCoop_DialogueMapWords))
    return -1;
  if ((out->dialogue_update == kCoopDialogue_Show || out->dialogue_update == kCoopDialogue_GameOver) &&
      !ReadDialogueWords(&r, out->dialogue_glyphs, kCoop_DialogueGlyphWords))
    return -1;
  if (out->dialogue_update == kCoopDialogue_GameOver &&
      !ReadDialogueWords(&r, out->game_over_font, kCoop_GameOverFontWords))
    return -1;
  if (!R8(&r, &out->has_game_over_obj) || out->has_game_over_obj > 1 ||
      (out->has_game_over_obj && !ReadDialogueWords(&r, out->game_over_obj, kCoop_GameOverObjWords)))
    return -1;
  if (!R8(&r, &out->has_iris) || out->has_iris > 1 ||
      (out->has_iris && !ReadDialogueWords(&r, out->iris, kCoop_IrisLines)))
    return -1;
  return (int)(r.p - in);
}
