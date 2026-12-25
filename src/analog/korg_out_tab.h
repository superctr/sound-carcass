/* The Korg M1's and 01/W's line outputs: generated tables.  Do not edit; the generator writes this file whole. */
#ifndef SCEMU_KORG_OUT_TAB_H
#define SCEMU_KORG_OUT_TAB_H

#include "analog/analog.h"

namespace scemu::analog
{

/* response at 31250 Hz
 *      Hz      dB     deg
 *      10    0.06    -0.3
 *      20    0.06    -0.5
 *      50    0.06    -1.3
 *     100    0.06    -2.6
 *     200    0.06    -5.2
 *     500    0.05   -12.9
 *    1000    0.00   -25.9
 *    2000   -0.19   -51.6
 *    5000   -1.34  -126.5
 *    8000   -3.01   162.1
 *   10000   -4.27   115.5
 *   12000   -5.63    69.2
 *   14000   -7.19    23.3
 */
constexpr double korg_out_m1_coef[17] = {
	0.75827812394578586, -0.18213578225150334, 4.6328667852999423, 4.3816676013245326,
	1.55, 0.60000000000000009, 0.028451968271401229, 0.025916863402257802,
	0.29999999999999999, 0, 0.50876495437291658, 0,
	0, 0, -5.1152798868787368, 0,
	-0.0051922466222933394,
};
constexpr BankDef korg_out_m1 = { 4, 1, korg_out_m1_coef };
constexpr double KORG_OUT_M1_LATENCY = 0.7812;
constexpr double KORG_OUT_M1_VOLTS = 6.1753;
constexpr double KORG_OUT_M1_VOLTS34 = 6.9242;

/* response at 31250 Hz
 *      Hz      dB     deg
 *      10    0.02    -0.2
 *      20    0.02    -0.5
 *      50    0.02    -1.2
 *     100    0.02    -2.3
 *     200    0.02    -4.7
 *     500    0.01   -11.7
 *    1000   -0.00   -23.5
 *    2000   -0.05   -47.0
 *    5000   -0.44  -117.7
 *    8000   -1.25   171.0
 *   10000   -2.05   123.0
 *   12000   -3.06    74.5
 *   14000   -4.41    25.7
 */
constexpr double korg_out_01rw_coef[17] = {
	1.75, 0.76000000000000001, -0.057479317498756149, -0.058003276246474521,
	1.2, 0.33750000000000002, 0.23352942546770528, 0.13897536446349307,
	0.14999999999999999, 0, 4.1789025932745689, 0,
	0, 0, -4.2890709709649331, 1.5491869107598211,
	-0.0059372503260028964,
};
constexpr BankDef korg_out_01rw = { 4, 1, korg_out_01rw_coef };
constexpr double KORG_OUT_01RW_LATENCY = 0.8125;
constexpr double KORG_OUT_01RW_VOLTS = 5.6893;
constexpr double KORG_OUT_01RW_VOLTS34 = 6.2861;

constexpr double KORG_OUT_RATE = 31250.000;

}

#endif
