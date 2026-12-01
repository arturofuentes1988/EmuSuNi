// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
//
// (EmuSuNi) Una fila de chips más ancha que su lugar (los tags de la pestaña Descargas, L2 / R2): cuáles se ven, para
// que el elegido se vea siempre. Sin dibujo: la pantalla (src/JackSparrowUi.cpp) mide y dibuja; esto lo prueba el PC.

#pragma once

#include <algorithm>
#include <vector>

namespace jsp
{

// `widths`: el ancho de cada chip (con su separación); `room`: el lugar que hay; `chosen`: el elegido; `first`: el
// primero que se veía antes (queda mientras el elegido se vea, para que la fila no salte). Devuelve el primero que se
// ve ahora y en *count cuántos caben desde él (al menos uno: el elegido).
inline int StripFirst(const std::vector<float>& widths, float room, int chosen, int first, int* count)
{
  const int n = static_cast<int>(widths.size());
  *count = 0;
  if (n == 0)
    return 0;
  chosen = std::clamp(chosen, 0, n - 1);
  first = std::clamp(first, 0, chosen);
  auto sum = [&](int a, int b) {  // de a a b, los dos incluidos
    float s = 0.0f;
    for (int i = a; i <= b; i++)
      s += widths[static_cast<size_t>(i)];
    return s;
  };
  // El elegido cabe: se corre el primero hasta que quepa.
  while (first < chosen && sum(first, chosen) > room)
    first++;
  // Al final de la fila sobra lugar: se vuelve atrás lo que quepa (se ven las más posibles).
  while (first > 0 && sum(first - 1, n - 1) <= room)
    first--;
  int c = 0;
  float used = 0.0f;
  while (first + c < n && used + widths[static_cast<size_t>(first + c)] <= room)
    used += widths[static_cast<size_t>(first + c++)];
  *count = std::max(c, chosen - first + 1);
  return first;
}

}  // namespace jsp
