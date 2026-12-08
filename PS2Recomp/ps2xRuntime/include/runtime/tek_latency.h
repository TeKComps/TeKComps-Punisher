#pragma once
// TeKComps input lag test (TEK_LATENCY_TEST="start,period,counts": seconds since the first input poll, seconds between,
// mouse counts). At each due time the host input adds one sudden mouse move of +counts / -counts (alternating) and
// the time is logged on Windows' high-resolution clock ("[latency] input N qpc T"), the same clock the screen-capture
// tool (tools\latency\tek-latency.exe, DXGI desktop duplication) stamps each new screen picture with. The time between
// the two = input to screen, measured end to end (minus the up-to-one-frame wait a real mouse has before the poll).
namespace tek_latency
{
    // Called once per input poll (the window's thread). True = add dx counts now.
    bool due(double &dx);
}
