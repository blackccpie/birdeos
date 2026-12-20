#include "tpu_detector.h"

#include "log.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#define cimg_use_jpeg
#include <CImg.h>

namespace
{
void close_fd(int& fd)
{
    if(fd >= 0)
    {
        ::close(fd);
        fd = -1;
    }
}

std::string errno_text(const char* what)
{
    return std::string(what) + ": " + std::strerror(errno);
}
}

tpu_detector::tpu_detector(std::string python, std::string script, std::string model)
    : m_python(std::move(python))
    , m_script(std::move(script))
    , m_model(std::move(model))
{
    if(m_python.empty() || ::access(m_python.c_str(), X_OK) != 0)
    {
        throw std::runtime_error("TPU python not found or not executable: " + m_python +
                                 " (run scripts/setup_tpu.sh or pass --tpu-python)");
    }

    if(!std::filesystem::exists(m_script))
    {
        throw std::runtime_error("TPU sidecar script not found: " + m_script +
                                 " (run from the repo root)");
    }

    if(!std::filesystem::exists(m_model))
    {
        throw std::runtime_error("TPU model not found: " + m_model +
                                 " (run scripts/setup_tpu.sh or pass --tpu-model)");
    }

    // writing to a sidecar that died must fail with EPIPE, not kill the app
    std::signal(SIGPIPE, SIG_IGN);

    int to_child[2] = {-1, -1};
    int from_child[2] = {-1, -1};

    if(::pipe(to_child) != 0 || ::pipe(from_child) != 0)
    {
        close_fd(to_child[0]);
        close_fd(to_child[1]);
        close_fd(from_child[0]);
        close_fd(from_child[1]);
        throw std::runtime_error(errno_text("cannot create TPU pipes"));
    }

    const pid_t pid = ::fork();
    if(pid < 0)
    {
        close_fd(to_child[0]);
        close_fd(to_child[1]);
        close_fd(from_child[0]);
        close_fd(from_child[1]);
        throw std::runtime_error(errno_text("cannot fork TPU sidecar"));
    }

    if(pid == 0)
    {
        // child: stdin/stdout become the pipes, stderr stays on the terminal
        ::dup2(to_child[0], STDIN_FILENO);
        ::dup2(from_child[1], STDOUT_FILENO);
        ::close(to_child[0]);
        ::close(to_child[1]);
        ::close(from_child[0]);
        ::close(from_child[1]);

        ::execl(m_python.c_str(), m_python.c_str(), m_script.c_str(), m_model.c_str(),
                static_cast<char*>(nullptr));
        ::_exit(127);
    }

    ::close(to_child[0]);
    ::close(from_child[1]);

    m_writer = to_child[1];
    m_reader = from_child[0];
    m_pid = static_cast<int>(pid);
}

tpu_detector::~tpu_detector()
{
    // closing stdin makes the sidecar's read() return EOF and it exits
    close_fd(m_writer);

    if(m_pid > 0)
    {
        int status = 0;
        while(::waitpid(m_pid, &status, 0) < 0 && errno == EINTR)
        {
        }
        m_pid = -1;
    }

    close_fd(m_reader);
}

void tpu_detector::set_thresholds(float bird_threshold, float log_threshold)
{
    m_bird_thresh.store(bird_threshold);
    m_log_thresh.store(log_threshold);
}

void tpu_detector::write_all(const void* data, std::size_t size)
{
    const char* cursor = static_cast<const char*>(data);

    while(size > 0)
    {
        const ssize_t written = ::write(m_writer, cursor, size);
        if(written < 0)
        {
            if(errno == EINTR)
            {
                continue;
            }
            throw std::runtime_error(errno_text("cannot send frame to the TPU sidecar"));
        }
        cursor += written;
        size -= static_cast<std::size_t>(written);
    }
}

std::string tpu_detector::read_line()
{
    for(;;)
    {
        const std::size_t newline = m_buffer.find('\n');
        if(newline != std::string::npos)
        {
            std::string line = m_buffer.substr(0, newline);
            m_buffer.erase(0, newline + 1);
            return line;
        }

        char chunk[4096];
        const ssize_t got = ::read(m_reader, chunk, sizeof(chunk));
        if(got < 0)
        {
            if(errno == EINTR)
            {
                continue;
            }
            throw std::runtime_error(errno_text("cannot read from the TPU sidecar"));
        }
        if(got == 0)
        {
            throw std::runtime_error("TPU sidecar stopped (see its error output above)");
        }
        m_buffer.append(chunk, static_cast<std::size_t>(got));
    }
}

detection_result tpu_detector::parse_result(int w, int h)
{
    std::string header;
    try
    {
        header = read_line();
    }
    catch(const std::exception& e)
    {
        throw std::runtime_error(std::string(e.what()) + " [frame " + std::to_string(w) + "x" +
                                 std::to_string(h) + "]");
    }

    std::istringstream head(header);
    int count = -1;
    if(!(head >> count) || count < 0)
    {
        throw std::runtime_error("bad TPU sidecar header: " + header);
    }

    const float bird_thresh = m_bird_thresh.load();
    const float log_thresh = m_log_thresh.load();

    detection_result result;
    result.objects.reserve(static_cast<std::size_t>(count));

    for(int i = 0; i < count; ++i)
    {
        const std::string line = read_line();

        // name\tprob\tx\ty\tw\th  (names like "traffic light" contain spaces)
        const std::size_t t1 = line.find('\t');
        const std::size_t t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
        const std::size_t t3 = t2 == std::string::npos ? t2 : line.find('\t', t2 + 1);
        const std::size_t t4 = t3 == std::string::npos ? t3 : line.find('\t', t3 + 1);
        const std::size_t t5 = t4 == std::string::npos ? t4 : line.find('\t', t4 + 1);

        if(t5 == std::string::npos)
        {
            throw std::runtime_error("bad TPU sidecar object line: " + line);
        }

        try
        {
            const std::string name = line.substr(0, t1);
            const float prob = std::stof(line.substr(t1 + 1, t2 - t1 - 1));
            const float x = std::stof(line.substr(t2 + 1, t3 - t2 - 1));
            const float y = std::stof(line.substr(t3 + 1, t4 - t3 - 1));
            const float bw = std::stof(line.substr(t4 + 1, t5 - t4 - 1));
            const float bh = std::stof(line.substr(t5 + 1));

            const bool is_bird = (name == "bird");

            // same semantics as darknetpp: bird hits above the bird threshold,
            // other classes only above the log threshold
            if(is_bird ? prob >= bird_thresh : prob >= log_thresh)
            {
                result.bird = result.bird || is_bird;
                result.objects.push_back({name, prob, is_bird, x, y, bw, bh});
            }
        }
        catch(const std::exception&)
        {
            throw std::runtime_error("bad TPU sidecar object line: " + line);
        }
    }

    std::sort(result.objects.begin(), result.objects.end(),
              [](const object_detection& a, const object_detection& b) { return a.prob > b.prob; });

    return result;
}

detection_result tpu_detector::detect(const std::uint8_t* img, int w, int h)
{
    if(w <= 0 || h <= 0)
    {
        throw std::runtime_error("invalid frame size for TPU detection");
    }

    std::ostringstream header;
    header << w << ' ' << h << ' '
           << m_bird_thresh.load() << ' ' << m_log_thresh.load() << '\n';
    const std::string header_text = header.str();

    write_all(header_text.data(), header_text.size());
    write_all(img, static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3u);

    return parse_result(w, h);
}

detection_result tpu_detector::detect(const std::string& filename)
{
    cimg_library::CImg<std::uint8_t> image(filename.c_str());
    return detect(image.data(), static_cast<int>(image.width()), static_cast<int>(image.height()));
}
