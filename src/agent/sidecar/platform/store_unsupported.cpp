#include <agent/sidecar/key_store.h>
#include "protocol/caliper_codes.gen.h"

namespace caliper_builder::agent {

const char* unsupported_store_reason();

namespace {
class UnsupportedKeyStore final : public KeyStore {
protected:
    static Error unsupported() {
        return {caliper_codes::kKeystoreUnsupported, unsupported_store_reason()};
    }
    Error do_set(const std::string&, const std::string&) override { return unsupported(); }
    KeyPresence do_has(const std::string&) override { return {unsupported(), false}; }
    Error do_remove(const std::string&) override { return unsupported(); }
    Error do_read(const std::string&, std::string*) override { return unsupported(); }
};

}  // namespace

std::unique_ptr<KeyStore> make_system_key_store() {
    return std::make_unique<UnsupportedKeyStore>();
}

}  // namespace caliper_builder::agent
