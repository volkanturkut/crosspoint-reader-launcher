// Android content-protection entry point: no LCP/Adobe DRM support in this
// port. Plain (unencrypted) EPUBs open normally; protected ones report an
// empty accessor, which makes Epub treat them as unreadable rather than crash.
#include <ContentProtection.h>

namespace freeink {
namespace content {

std::unique_ptr<ContentDecryptor> openProtectedBook(const std::string&, std::string& err) {
  err.clear();
  return nullptr;
}

}  // namespace content
}  // namespace freeink
