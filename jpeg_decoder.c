/* picojpeg is compiled with the SDK's freestanding flags. Limit the warning
 * allowances to this upstream dependency's legacy integer arithmetic. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wconversion"
#pragma clang diagnostic ignored "-Wunused-but-set-variable"
#pragma clang diagnostic ignored "-Wunused-function"
#include "vendor/picojpeg.c"
#pragma clang diagnostic pop
