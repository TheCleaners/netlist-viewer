/* Print a floating-point number in engineering notation */
/* Documentation: http://www.cs.tut.fi/~jkorpela/c/eng.html */

#define MICRO "u"      /* plain ASCII, same letter used by SPICE */

#define PREFIX_START (-24)
/* Smallest power of ten for which there is a prefix defined.
   If the set of prefixes will be extended, change this constant
   and update the table "prefix". */

#include <stdio.h>
#include <math.h>
#include <string>

#define PREFIX_END      (PREFIX_START+(int)((sizeof(prefix)/sizeof(char *)-1)*3))

/* "digits" is the number of significant digits; it must be >= 3 */
std::string eng(double value, int digits, int numeric)
{
    static const char *prefix[] = {
      "y", "z", "a", "f", "p", "n", MICRO, "m", "",
      "k", "M", "G", "T", "P", "E", "Z", "Y"
    }; 

    if (value == 0.)
        return "0";

    std::string sign;
    if (value < 0.)
    {
        sign = "-";
        value = -value;
    }

    int expof10 = (int)floor(log10(value)/3)*3;
    value /= pow(10., expof10);

    // would the mantissa be rounded up to 1000?
    if (value >= 1000. - 0.5*pow(10., 3-digits))
    {
        value /= 1000.;
        expof10 += 3;
    }

    // NOTE: %g drops the trailing zeros
    char mantissa[50], exponent[20];
    snprintf(mantissa, sizeof(mantissa), "%.*g", digits, value);

    if (numeric || expof10 < PREFIX_START || expof10 > PREFIX_END)
    {
        snprintf(exponent, sizeof(exponent), "e%d", expof10);
        return sign + mantissa + exponent;
    }

    if (expof10 == 0)
        return sign + mantissa;
    return sign + mantissa + " " + prefix[(expof10-PREFIX_START)/3];
}
