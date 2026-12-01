// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// La red de la consola: curl con Mbed TLS. Como en el emulador del dueño, cada servidor se busca con el resolvedor de
// la PS4 y se le pasa a curl (CURLOPT_RESOLVE), y las redirecciones se siguen aquí una por una: así cada servidor,
// también el de una redirección, se mira contra la lista de bloqueados (src/HostBlock.h) antes de conectar.

#pragma once

#include <memory>
#include <string>

#include "Transport.h"

namespace jsp
{

// Prepara la red de la PS4 (libSceNet, curl). false si no está.
bool NetInit();
// (00.10) Al salir, con los hilos de red ya parados: cierra curl (y sus conexiones) y el pool de la red.
void NetShutdown();
std::unique_ptr<Transport> MakeCurlTransport(const std::string& ca_file, const std::string& user_agent);
}  // namespace jsp
