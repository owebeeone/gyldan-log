#include <gyldan_log.h>
#include <sstream>

int main() {
    namespace gl = gyldan::log;
    std::ostringstream output;
    gl::Runtime logging{gl::Settings{.default_threshold = gl::Level::debug},
                        gl::TextReporter{gl::StreamSink{output}}};
    auto logger = logging.logger("consumer");
    GYLDAN_LOG_DEBUG(logger, "consumer.ready", "value", 42);
    logging.stop_and_drain();
    return output.str().find("consumer.ready") == std::string::npos ? 1 : 0;
}
