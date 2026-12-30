#include "utts/core/audio/provenance.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace utts::audio {

namespace {

std::string xml_escaped(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default:
            // Control characters have no place in XML; a name does not need them.
            if (static_cast<unsigned char>(c) >= 0x20) out += c;
        }
    }
    return out;
}

// ID3v2.3 text without a byte order mark is ISO 8859-1; names of models and of this program
// are ASCII, and what is not becomes a question mark.
std::string latin_text(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x20 && byte < 0x7F) out += c;
        else if (byte >= 0xC0 || byte < 0x20) out += '?';  // the first byte of a character, or a control
    }
    return out;
}

std::string xmp_packet(const SyntheticMark & mark) {
    std::string xmp = "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
                      "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">\n"
                      " <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
                      "  <rdf:Description rdf:about=\"\"\n"
                      "    xmlns:Iptc4xmpExt=\"http://iptc.org/std/Iptc4xmpExt/2008-02-29/\"\n"
                      "    xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"\n"
                      "    xmlns:dc=\"http://purl.org/dc/elements/1.1/\"\n"
                      "    Iptc4xmpExt:DigitalSourceType=\"";
    xmp += kSyntheticSourceType;
    xmp += "\"\n    xmp:CreatorTool=\"" + xml_escaped(mark.software) + "\">\n"
           "   <dc:description>\n"
           "    <rdf:Alt>\n"
           "     <rdf:li xml:lang=\"x-default\">" + xml_escaped(synthetic_comment(mark)) + "</rdf:li>\n"
           "    </rdf:Alt>\n"
           "   </dc:description>\n"
           "  </rdf:Description>\n"
           " </rdf:RDF>\n"
           "</x:xmpmeta>\n"
           "<?xpacket end=\"r\"?>";
    return xmp;
}

void append(std::vector<uint8_t> & out, std::string_view bytes) { out.insert(out.end(), bytes.begin(), bytes.end()); }

void append_le32(std::vector<uint8_t> & out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
}

void append_be32(std::vector<uint8_t> & out, uint32_t value) {
    for (int i = 3; i >= 0; --i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
}

// A RIFF chunk: its name, its size, its bytes, and one more byte when the size is odd.
void append_chunk(std::vector<uint8_t> & out, const char * name, std::string_view bytes) {
    append(out, std::string_view(name, 4));
    append_le32(out, static_cast<uint32_t>(bytes.size()));
    append(out, bytes);
    if (bytes.size() & 1) out.push_back(0);
}

// An entry of an INFO list: text that ends in a zero.
void append_info(std::string & list, const char * name, const std::string & text) {
    if (text.empty()) return;
    std::vector<uint8_t> entry;
    append_chunk(entry, name, std::string_view(text.c_str(), text.size() + 1));
    list.append(entry.begin(), entry.end());
}

void append_frame(std::vector<uint8_t> & tag, const char * name, std::string_view body) {
    append(tag, std::string_view(name, 4));
    append_be32(tag, static_cast<uint32_t>(body.size()));
    tag.push_back(0);
    tag.push_back(0);
    append(tag, body);
}

}  // namespace

std::string synthetic_comment(const SyntheticMark & mark) {
    std::string text = "AI-generated: synthetic speech made by a text-to-speech model";
    if (!mark.model.empty()) text += " (" + mark.model + ")";
    return text;
}

std::vector<uint8_t> wav_synthetic_chunks(const SyntheticMark & mark) {
    std::string list = "INFO";
    append_info(list, "ICMT", latin_text(synthetic_comment(mark)));
    append_info(list, "ISFT", latin_text(mark.software));
    std::vector<uint8_t> out;
    append_chunk(out, "LIST", list);
    append_chunk(out, "_PMX", xmp_packet(mark));
    return out;
}

std::vector<uint8_t> mp3_synthetic_tag(const SyntheticMark & mark, size_t size) {
    using namespace std::string_view_literals;
    std::vector<uint8_t> frames;
    const std::string comment = latin_text(synthetic_comment(mark));
    // A comment: the encoding (0, ISO 8859-1), its language, an empty description, the text.
    append_frame(frames, "COMM", std::string("\0eng\0"sv) + comment);
    // A text of the user's kind: the encoding, what it is called, what it says.
    append_frame(frames, "TXXX", std::string("\0DigitalSourceType\0"sv) + kSyntheticSourceType);
    if (!mark.software.empty()) append_frame(frames, "TSSE", std::string("\0"sv) + latin_text(mark.software));
    append_frame(frames, "PRIV", std::string("XMP\0"sv) + xmp_packet(mark));
    // Zeros after the last frame are padding, which every reader of the tag skips.
    if (size != 0) {
        if (frames.size() + 10 > size) return {};
        frames.resize(size - 10, 0);
    }

    std::vector<uint8_t> tag;
    append(tag, "ID3"sv);
    tag.push_back(3);  // version 2.3.0
    tag.push_back(0);
    tag.push_back(0);  // no flags
    // The size, seven bits to a byte, so that no byte of it looks like the start of a frame of sound.
    const auto length = static_cast<uint32_t>(frames.size());
    for (int shift = 21; shift >= 0; shift -= 7) tag.push_back(static_cast<uint8_t>((length >> shift) & 0x7F));
    tag.insert(tag.end(), frames.begin(), frames.end());
    return tag;
}

bool has_synthetic_mark(std::span<const uint8_t> file) {
    const std::string_view wanted(kSyntheticSourceType);
    return std::search(file.begin(), file.end(), wanted.begin(), wanted.end()) != file.end();
}

}  // namespace utts::audio
