#pragma once

namespace faifocode::control_crypto {

// Keeps OpenSSL's default provider loaded until the process ends. Call it once at the start of
// a long-running program, before it hashes anything.
//
// Where Qt hashes with OpenSSL, every QCryptographicHash and QMessageAuthenticationCode loads
// that provider and unloads it again. If such a hash is the first thing in the process to use
// OpenSSL, nothing else ever holds the provider: each unload throws away its algorithms and each
// load builds them again. A hash then costs over 100 µs instead of about 1 µs, leaves some memory
// behind and gets slower with every hash made, for as long as the process runs.
//
// False when OpenSSL cannot load the provider; hashing still works then, only slowly.
bool keepDefaultProviderLoaded();

} // namespace faifocode::control_crypto
