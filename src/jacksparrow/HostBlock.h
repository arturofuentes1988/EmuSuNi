// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// Regla fija: la consola nunca se conecta a los servidores del fabricante de la consola. Cada servidor se mira aquí
// antes de conectar (también cada redirección), y al agregar un enlace. Los nombres bloqueados no están escritos en
// el código: se comparan por su hash (FNV-1a de 64 bits), y la prueba del PC los lleva en ROT13.

#pragma once

#include <string>

namespace jsp
{

// true: no se conecta a ese servidor (el nombre tal cual lo da el enlace, en cualquier mayúscula).
bool HostBlocked(const std::string& host);

// El servidor de un enlace ("https://a.b.c:8080/x" -> "a.b.c"); vacío si no se entiende.
std::string HostOf(const std::string& url);
}  // namespace jsp
