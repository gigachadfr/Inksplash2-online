// Prepared shaders (user 2026-12-26: "a tool to precompile the game's shaders, people on modest PCs or AMD need it").
// cache/prepared.bin holds what the driver compiled for each shader, one small VkPipelineCache per entry, written once by
// "inksplash2 --prepare-shaders" (exec.c sl_*; the launcher's button) and read entry by entry when the game first needs a shader:
// nothing is loaded at the start, so the memory in use stays that of the shaders on screen. Entries are named by content
// (the SPIR-V key of the shader's translated text + its descriptor layout), so an update of the translator only redoes the shaders
// whose text changed; another driver or graphics card starts the file again.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vk.h"

bool vk_prep_open(uint64_t form, bool write);   // form: what the pipelines depend on besides the shader. write: the preparation (starts a new file when needed)
bool vk_prep_on(void);                          // a file for this driver is open
bool vk_prep_writing(void);
bool vk_prep_has(uint64_t key);
VkPipelineCache vk_prep_cache(uint64_t key);    // a cache holding that entry (the caller destroys it); preparation: an empty one; NULL: no entry
void vk_prep_store(uint64_t key, VkPipelineCache c);   // preparation: the entry = what c holds now
bool vk_prep_full(void);                        // preparation: this process must end, a new one goes on (prep.c has_dictionary)
bool vk_prep_claim(uint64_t key);
void vk_prep_release(uint64_t key);
bool vk_prep_wait(uint64_t key);
void vk_prep_mark(uint64_t key);                       // preparation: an entry without data ("this shader is ready")
void vk_prep_list(uint64_t key, const uint64_t *keys, int n);   // preparation: an entry that is a list of keys...
int vk_prep_listed(uint64_t key, uint64_t *keys, int max);      // ...read back
extern _Thread_local uint64_t vk_prep_seen[32];        // preparation: the entries this thread asked for or made since it set the count to 0
extern _Thread_local int vk_prep_nseen, vk_prep_made;  // (made: those it wrote)
// End of a complete preparation: when much of the file is entries of older versions of the game, writes it again with those of keep only.
void vk_prep_clean(uint64_t *keep, size_t n);
bool vk_prep_unpacked(void);   // (vk_prep_clean has work to do even when no shader does)
uint32_t vk_prep_count(uint64_t *bytes);
