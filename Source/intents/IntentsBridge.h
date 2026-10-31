#pragma once

// What the Shortcuts actions (Swift, App Intents) call in the app. All of it runs on the main thread.
#ifdef __cplusplus
extern "C" {
#endif

int zh_intent_chain_count(void);
// Copies the name of saved chain `index` into `out` (UTF-8, always terminated). Returns 0 if there is no such chain.
int zh_intent_chain_name(int index, char* out, int outSize);
// Loads a chain by name; delta +1 / -1 loads the next / previous one instead. Copies the loaded chain's name into
// `out`. Returns 0 when there is nothing to load.
int zh_intent_load_chain(const char* name, int delta, char* out, int outSize);
// mode 0 turns processing off (bypass), 1 on, 2 toggles. Returns 1 when processing ends up on. (The older "Processing" action.)
int zh_intent_processing(int mode);
// mode 0 turns bypass off, 1 on, 2 toggles. Returns 1 when bypass ends up on.
int zh_intent_bypass(int mode);
int zh_intent_scene_count(void);
// Copies the name of saved scene `index` into `out`. Returns 0 if there is no such scene.
int zh_intent_scene_name(int index, char* out, int outSize);
// Recalls a scene by name; delta +1 / -1 recalls the next / previous one instead. Copies its name into `out`. Returns 0 when there is none.
int zh_intent_load_scene(const char* name, int delta, char* out, int outSize);

#ifdef __cplusplus
}
#endif
