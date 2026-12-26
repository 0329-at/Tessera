#ifndef TESSERA_EXCEPTIONS_HPP
#define TESSERA_EXCEPTIONS_HPP

#include <stdexcept>

namespace tessera {

/// Thrown when a table cannot be built, for example because keys are duplicated.
/// Derives from std::logic_error so standard handlers can catch it.
class construction_error : public std::logic_error {
public:
    constexpr explicit construction_error(const char* message) : std::logic_error(message) {}
};

/// Thrown by operator[] when the requested key is absent.  Derives from
/// std::out_of_range so standard handlers can catch it.
class out_of_range : public std::out_of_range {
public:
    constexpr explicit out_of_range(const char* message) : std::out_of_range(message) {}
};

} // namespace tessera

#endif // TESSERA_EXCEPTIONS_HPP
