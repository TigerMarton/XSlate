#pragma once

// Where the update check asks for the latest release.
//
// Points directly at GitHub's releases/latest endpoint for XSlate. No
// secondary host or device-report relay is used.
//
// A pure header, so host-tests/devreport can assert the URL and confirm
// that release checks do not send device telemetry headers.

namespace release_sources {

constexpr const char* const kUrls[] = {
    "https://api.github.com/repos/glintux/XSlate/releases/latest",
};
constexpr int kCount = static_cast<int>(sizeof(kUrls) / sizeof(kUrls[0]));

}  // namespace release_sources
