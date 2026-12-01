// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// (02.06, the owner: L2 / R2 only the Online tab's pages, "si no se confundirán") The Friends page's tabs - Chats,
// Friends, Recent, Requests - with Cross held: Cross + L2 the tab before, Cross + R2 the one after. Cross's own action
// (the row selected: its actions, a chat's) comes on its release, and only when nothing else was pressed while it was
// held - going through the tabs never acts on a row. Used by src/Menu.cpp (CrossChordInput) on that page alone; the PC
// test (local/herramientas/prueba-0206) runs it as it is.

#pragma once

#include <cstdint>

class CrossChord
{
public:
  // One pass of the menu's buttons: `active` the page shown with nothing over it (a panel, a picker, the keyboard, a
  // question); `held` the buttons down now, `pressed` this pass's fresh ones (the menu's bits: cross, l2, r2 say
  // which). Gives back the presses the menu acts on - Cross held back until its release (then given as a press, when
  // nothing else came meanwhile), L2 / R2 taken when they are the chord's - and in `tab` the tab's step (-1, +1, 0).
  // A pass not active: the presses as they are, a Cross waiting forgotten.
  uint32_t Apply(bool active, uint32_t held, uint32_t pressed, uint32_t cross, uint32_t l2, uint32_t r2, int* tab)
  {
    *tab = 0;
    if (!active)
    {
      m_armed = m_spoiled = false;
      return pressed;
    }
    const bool cross_down = (held & cross) != 0, cross_new = (pressed & cross) != 0;
    if (cross_new)
    {
      m_armed = true;
      m_spoiled = false;
    }
    const bool chord = cross_down || cross_new || m_armed;
    uint32_t out = pressed & ~cross;
    if ((pressed & (l2 | r2)) && chord)
    {
      *tab = (pressed & r2) ? 1 : -1;  // (both at once: the one after)
      out &= ~(l2 | r2);
      m_spoiled = true;
    }
    else if (m_armed && (pressed & ~cross) != 0)
    {
      m_spoiled = true;  // another button while Cross is held: it acts, Cross won't
    }
    // Let go (or, a tour's press, never held): its action now - unless the chord or another button came meanwhile.
    if (m_armed && !cross_down)
    {
      if (!m_spoiled)
        out |= cross;
      m_armed = m_spoiled = false;
    }
    return out;
  }
  bool Waiting() const { return m_armed; }  // Cross down, its action waiting for its release

private:
  bool m_armed = false;    // Cross pressed on the page: its action on its release
  bool m_spoiled = false;  // the chord (or another button) came while it was held: no action
};
