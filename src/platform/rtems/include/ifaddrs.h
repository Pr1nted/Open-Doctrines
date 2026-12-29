/* RTEMS without libbsd has no network interfaces to list: the DOS build's
 * stand-in, where getifaddrs fails and no LAN address is shown. */
#pragma once
#include "../../dos/include/ifaddrs.h"
