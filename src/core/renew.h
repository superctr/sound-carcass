#ifndef SCEMU_RENEW_H
#define SCEMU_RENEW_H

#include <memory>

namespace scemu::core
{

/* An object back to its value-initialised state in place (zero fields, empty owners), without the temporary an
 * assignment from T{} would put on the stack. */
template <class T> void renew(T *object)
{
	std::destroy_at(object);
	std::construct_at(object);
}

}

#endif
