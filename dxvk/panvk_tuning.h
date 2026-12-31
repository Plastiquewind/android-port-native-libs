#pragma once
/* What DXVK does differently on PanVK, Mesa's Vulkan driver for Arm Mali GPUs. Every other driver gets upstream's
 * behaviour: the switches below are all false there, and none of the code behind them runs.
 *
 * VOID_PANVK_TUNING takes switches away for a comparison: "0" turns all of them off, a list such as "-join,-etc2"
 * the named ones. "newer" is off until the list asks for it with "+newer". shadowBoxes is different too: it relies on
 * how a game draws its shadow volumes, so it is off until a port asks for it with VOID_SHADOW_VOLUME_BOXES=1. */
#include <cstdlib>
#include <cstring>
#include <string>

namespace dxvk {

  struct DxvkPanvkTuning {
    bool active      = false;  // the driver is PanVK
    bool marking     = false;  // stencil marking shares a render pass with the drawing after it
    bool join        = false;  // a pass on the same colour and depth pair goes on instead of being split
    bool shadowBoxes = false;  // shadow volumes limit their render pass to the tiles they can touch
    bool etc2        = false;  // DXT1 and DXT4/5 textures are stored as ETC2
    bool later       = false;  // that conversion happens on other threads while the game goes on
    bool gpu         = false;  // and that of large textures in a compute shader
    bool uploads     = false;  // texture uploads that follow each other share their barriers
    bool chunks      = false;  // memory comes in blocks of at most 32 MiB
    bool awake       = false;  // the CPU core that takes the GPU's interrupts does not sleep while frames are shown
    bool wait        = false;  // a short sleep between polls of an unfinished query instead of none
    bool ram         = false;  // textures the CPU reads again are kept in ordinary memory until their upload
    bool blank       = false;  // draws that can change nothing are left out
    bool copies      = false;  // copies of a render target that nothing reads are left out
    bool swaps       = false;  // a whole copy of a render target exchanges the two images' memory instead
    bool clears      = false;  // a clear of part of the depth target happens inside the pass that follows
    bool colors      = false;  // and so does one of part of the colour target, with or without depth
    bool submits     = false;  // DXVK's own choice when to submit work waits for the end of a pass
    bool areas       = false;  // a render pass covers no more than the viewport of its draws
    bool newer       = false;  // driver switches for command-stream GPUs that its author leaves off; only with "+newer"

    static bool named(const char* list, const char* name) {
      const std::string all = std::string(",") + (list ? list : "") + ",";
      return all.find(std::string(",-") + name + ",") != std::string::npos;
    }

    static bool added(const char* list, const char* name) {
      const std::string all = std::string(",") + (list ? list : "") + ",";
      return all.find(std::string(",+") + name + ",") != std::string::npos;
    }

    static bool disabled(const char* list) { return list && !std::strcmp(list, "0"); }

    static DxvkPanvkTuning parse(bool panvk, const char* list, const char* boxes) {
      DxvkPanvkTuning t;
      t.active = panvk && !disabled(list);
      if (!t.active)
        return t;
      t.marking     = !named(list, "marking");
      t.join        = !named(list, "join") && t.marking;   // joined passes build on the marking ones
      t.shadowBoxes = boxes && !std::strcmp(boxes, "1") && !named(list, "boxes");
      t.etc2        = !named(list, "etc2");
      t.later       = !named(list, "later") && t.etc2;
      t.gpu         = !named(list, "gpu") && t.etc2;
      t.uploads     = !named(list, "uploads");
      t.chunks      = !named(list, "chunks");
      t.awake       = !named(list, "awake");
      t.wait        = !named(list, "wait");
      t.ram         = !named(list, "ram");
      t.blank       = !named(list, "blank");
      t.copies      = !named(list, "copies");
      t.swaps       = !named(list, "swaps") && t.copies;   // only held copies are exchanged
      t.clears      = !named(list, "clears");
      t.colors      = !named(list, "colors") && t.clears;
      t.submits     = !named(list, "submits") && t.join;   // which knows when a pass goes on
      t.areas       = !named(list, "areas");
      t.newer       = added(list, "newer");   // no run on such a GPU has shown them to be safe
      return t;
    }

    static DxvkPanvkTuning get(bool panvk) {
      return parse(panvk, std::getenv("VOID_PANVK_TUNING"), std::getenv("VOID_SHADOW_VOLUME_BOXES"));
    }

#if defined(__ANDROID__)
    /* Before vkCreateDevice. A value that is already set wins, for example one from the port's env.txt.
     * The PANVK_* names are those of the faux123 builds; only their code for G610, G615, G710 and later reads them,
     * and other builds ignore them. PANVK_NOFLUSH and PANVK_SKIP_CMDBUF_CLEAN stay unset: they leave out cache
     * cleaning.
     * VOID_DXVK_QUERY_WAIT_US (query_wait.inc) is read at the first unfinished query. The host always sets it, to 0
     * unless the port or the player chose a value, so 0 counts as not set here; "-wait" keeps it. With 0 the game's
     * render thread polls tens of thousands of times per frame while a Mali GPU works. */
    void setEnvironment() const {
      if (!active) return;
      const char* chosen = std::getenv("VOID_DXVK_QUERY_WAIT_US");
      if (wait && (!chosen || !std::strcmp(chosen, "0")))
        ::setenv("VOID_DXVK_QUERY_WAIT_US", "50", 1);
      if (!newer) return;
      ::setenv("PANVK_KBASE_KEEPALIVE_MS", "4", 0);
      ::setenv("PANVK_FINISH_IDLE", "1", 0);
      ::setenv("PANVK_WAIT_NARROW", "1", 0);
      ::setenv("PANVK_STAGE_WAITS", "1", 0);
      ::setenv("PANVK_PUSH_SKIP", "7", 0);
    }
#endif

    std::string describe() const {
      std::string s;
      auto add = [&] (bool on, const char* name) { if (on) { if (!s.empty()) s += ", "; s += name; } };
      add(marking, "marking"); add(join, "join"); add(shadowBoxes, "boxes"); add(etc2, "etc2"); add(later, "later"); add(gpu, "gpu");
      add(uploads, "uploads"); add(chunks, "chunks"); add(awake, "awake"); add(wait, "wait"); add(ram, "ram"); add(blank, "blank"); add(copies, "copies");
      add(swaps, "swaps"); add(clears, "clears"); add(colors, "colors");
      add(submits, "submits"); add(areas, "areas"); add(newer, "newer");
      return s.empty() ? "nothing" : s;
    }
  };

}
