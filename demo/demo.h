/* Shared between the subsystems (QNX) and the ground station (Linux). */
#pragma once

#define DEMO_PORT_TELEMETRY 10   /* any request -> one line of text */
#define DEMO_PORT_COMMAND   11   /* text command -> text answer */

#define DEMO_ADDR_GROUND    1
#define DEMO_ADDR_ROUTER    16
#define DEMO_ADDR_EPS       17
#define DEMO_ADDR_ADCS      18
#define DEMO_ADDR_PAYLOAD   19
