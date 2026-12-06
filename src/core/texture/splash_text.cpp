#include "core/texture/splash_text.hpp"

#include "core/texture/atlas_image.hpp"

namespace mc::texture {

void parseSplashes(std::string_view text, std::vector<std::string>* out)
{
    out->clear();
    usize pos = 0;
    while (pos <= text.size()) {
        usize end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(pos, end - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        if (!line.empty()) {
            out->emplace_back(line);
        }
        pos = end + 1;
    }
}

void loadPackSplashes(io::FileSystem& fs, std::string_view packPath,
                      std::vector<std::string>* out)
{
    out->clear();
    if (packPath.empty()) {
        return;
    }
    std::vector<u8> bytes;
    if (readPackFile(fs, packPath, kSplashFile, &bytes) != PackError::Ok) {
        return;
    }
    parseSplashes(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
                  out);
}

}  // namespace mc::texture
