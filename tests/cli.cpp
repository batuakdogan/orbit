#include "orbit/cli.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <sstream>
#include <string>

TEST_CASE("Help lists the supported options on standard output") {
    std::ostringstream output;
    std::ostringstream error;

    REQUIRE(orbit::cli::run(std::array{"--help"}, output, error) == 0);
    CHECK(error.str().empty());
    CHECK(output.str().starts_with("Usage: orbit "));
    CHECK(output.str().find("--help") != std::string::npos);
    CHECK(output.str().find("--version") != std::string::npos);
}

TEST_CASE("Usage errors return 2 and leave standard output empty") {
    std::ostringstream output;
    std::ostringstream error;

    SECTION("Missing option") {
        CHECK(orbit::cli::run({}, output, error) == 2);
    }
    SECTION("Unknown option") {
        CHECK(orbit::cli::run(std::array{"--unknown"}, output, error) == 2);
        CHECK(error.str().find("--unknown") != std::string::npos);
    }
    SECTION("An extra argument invalidates an otherwise valid option") {
        CHECK(orbit::cli::run(std::array{"--version", "extra"}, output, error) == 2);
    }

    CHECK(output.str().empty());
    CHECK(error.str().find("Usage: orbit ") != std::string::npos);
}
