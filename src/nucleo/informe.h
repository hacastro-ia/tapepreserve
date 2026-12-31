//
//  informe.h — manifiesto JSON, informe de texto y SHA-256
//
#ifndef TP_INFORME_H
#define TP_INFORME_H

#include <cstdint>
#include <string>

#include "nucleo/divisor.h"

namespace tp {

bool sha256Archivo(const std::string &ruta, std::string *hex, uint64_t *bytes = nullptr);

std::string generarManifiestoJson(const ResultadoDivision &res, const OpcionesDivision &op);
std::string generarInformeTxt(const ResultadoDivision &res, const OpcionesDivision &op);

} // namespace tp

#endif
