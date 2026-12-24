#include "cloud/OpenSslProvider.h"

#include <openssl/err.h>
#include <openssl/provider.h>

namespace faifocode::control_crypto {

bool keepDefaultProviderLoaded() {
    // The reference is never released on purpose; OpenSSL frees the provider at exit. As Qt does,
    // leave the fallback providers of an OpenSSL configuration as they are.
    static const bool loaded = [] {
        ERR_set_mark();
        const bool found = OSSL_PROVIDER_try_load(nullptr, "default", 1) != nullptr;
        ERR_pop_to_mark();
        return found;
    }();
    return loaded;
}

} // namespace faifocode::control_crypto
