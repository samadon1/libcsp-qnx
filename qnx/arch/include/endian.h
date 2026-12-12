/*
 * QNX 8.0 has no <endian.h>. The htobe16()/be32toh() family that libcsp
 * uses is declared in <net/netbyte.h>.
 */
#pragma once

#include <net/netbyte.h>
