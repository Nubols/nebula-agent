// Optional local TLS/HTTP compatibility probe. Not linked into Nubols.
#include <curl/curl.h>
#include <iostream>
#include <string>

static size_t receive(char* data, size_t size, size_t count, void* context) {
    auto* body = static_cast<std::string*>(context);
    body->append(data, size * count);
    return size * count;
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    CURL* curl = curl_easy_init();
    if (!curl) return 2;
    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, argv[1]);
    if (std::string(argv[2]) != "default") curl_easy_setopt(curl, CURLOPT_CAINFO, argv[2]);
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
    curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    auto* info = curl_version_info(CURLVERSION_NOW);
    std::cerr << info->version << " TLS=" << info->ssl_version << " HTTP2="
              << bool(info->features & CURL_VERSION_HTTP2) << " code=" << result << '\n';
    curl_global_cleanup();
    if (std::string(argv[3]) == "reject") return result == CURLE_PEER_FAILED_VERIFICATION ? 0 : 1;
    if (result != CURLE_OK || status != 200 || !(info->features & CURL_VERSION_HTTP2)) return 1;
    std::cout << body;
    return 0;
}
