#include <NovaKeyHook.h>
#include <cassert>
#include <iostream>

int main() {
  using namespace nova::keyhook;
  Snapshot state;
  Event key;
  key.vk = 'A';
  key.physical = kAlt;
  assert(!Decide(key, state, 0).swallow);
  state.armed = true;
  state.configured = kAlt;
  state.candidateMask = 1;
  auto hit = Decide(key, state, 0);
  assert(hit.swallow && hit.chord && hit.letter && hit.index == 0);
  key.vk = 'B';
  assert(!Decide(key, state, 0).swallow);
  state.scope = 1;
  state.candidateMask = 0;
  auto all = Decide(key, state, 0);
  assert(all.swallow && all.chord);
  key.physical = kAlt | kShift;
  assert(!Decide(key, state, 0).swallow);
  key.keyUp = true;
  assert(Decide(key, state, 2).release);
  assert(!Decide(key, state, 0).swallow);
  key.vk = VK_LMENU;
  key.physical = 0;
  OwnedEdgeMask().store(kAlt);
  auto release = Decide(key, state, 0);
  assert(release.swallow && release.edge && release.release);
  OwnedEdgeMask().store(0);
  assert(!Decide(key, state, 0).swallow);
  key.keyUp = false;
  key.physical = kAlt;
  assert(Decide(key, state, 0).edge);
  key.physical |= kShift;
  assert(!Decide(key, state, 0).swallow);
  std::cout << "capture hook decisions: "
               "matched/all-zero-mask/miss/extra-modifier/owned-release passed "
               "(no hooks started)\n";
}
