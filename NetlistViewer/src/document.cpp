/////////////////////////////////////////////////////////////////////////////
// Name:        document.cpp
// Purpose:     The files in the native format (NVS)
// Licence:     MIT licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wx.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <sstream>
#include <string_view>
#include <vector>

#include <boost/serialization/string.hpp>
#include <boost/serialization/vector.hpp>

#include "devices.h"
#include "document.h"

namespace
{

//! The first line of the files is this one followed by the version and by the checksum of the
//! rest; the old files are just a Boost archive with one circuit.
constexpr std::string_view SIGNATURE = "NetlistViewer document ";
constexpr int VERSION = 1;

//! The FNV-1a hash. The damaged files must be refused before reading them, because Boost trusts
//! the lengths written in them and could allocate a huge amount of memory.
std::uint64_t getChecksum(std::string_view data)
{
    std::uint64_t hash = 0xcbf29ce484222325;
    for (const unsigned char c : data)
        hash = (hash ^ c) * 0x100000001b3;
    return hash;
}

//! Each circuit has its own archive, as in the old files: this way an error while reading one of
//! them doesn't affect the others.
std::string saveCircuit(const svCircuit& circuit)
{
    std::ostringstream os;
    {
        boost::archive::text_oarchive archive(os);
        svDeviceFactory::registerAllDevicesForSerialization(archive);
        archive << circuit;
    }
    return os.str();
}

void loadCircuit(const std::string& contents, svCircuit& circuit)
{
    std::istringstream is(contents);
    boost::archive::text_iarchive archive(is);
    svDeviceFactory::registerAllDevicesForSerialization(archive);
    archive >> circuit;
}

} // namespace

std::string saveDocument(const svDocument& document)
{
    std::ostringstream os;
    {
        boost::archive::text_oarchive archive(os);
        const size_t count = document.circuits.size();
        archive << count;
        for (const svCircuit& circuit : document.circuits)
        {
            const std::string data = saveCircuit(circuit);
            const svSubcircuitDefinition& definition = circuit.getDefinition();
            archive << data << definition.parameters << definition.directives;
        }

        const size_t flatCount = document.flatCircuits.size();
        archive << flatCount;
        for (const auto& [index, circuit] : document.flatCircuits)
        {
            const std::string data = saveCircuit(circuit);
            archive << index << data;
        }

        const bool hasView = document.view.has_value();
        const svView view = document.view.value_or(svView());
        archive << document.missing << document.current << document.flat
                << hasView << view.gridSize << view.center.x << view.center.y;
    }
    const std::string body = os.str();
    return std::format("{}{} {:016x}\n", SIGNATURE, VERSION, getChecksum(body)) + body;
}

std::expected<svDocument, wxString> loadDocument(const std::string& contents)
{
    const auto invalid = [] { return std::unexpected(wxString("The file is damaged or it's not a NVS file")); };
    svDocument ret;
    try
    {
        if (!contents.starts_with(SIGNATURE))
        {
            // in the old files the ends of line can be those of Windows
            std::string text(contents);
            for (size_t pos=0; (pos = text.find("\r\n", pos)) != std::string::npos; )
                text.erase(pos, 1);

            ret.circuits.resize(1);
            loadCircuit(text, ret.circuits[0]);
            ret.oldFormat = true;
            return ret;
        }

        const size_t end = contents.find('\n');
        if (end == std::string::npos)
            return invalid();
        char* next = nullptr;
        if (std::strtol(contents.c_str() + SIGNATURE.size(), &next, 10) > VERSION)
            return std::unexpected(wxString("The file was saved by a newer version of this program"));

        const std::string body = contents.substr(end + 1);
        if (std::strtoull(next, nullptr, 16) != getChecksum(body))
            return invalid();
        std::istringstream is(body);
        boost::archive::text_iarchive archive(is);

        // NOTE: every item takes some bytes: this avoids huge allocations with the damaged files
        size_t count = 0;
        archive >> count;
        if (count == 0 || count > contents.size())
            return invalid();
        ret.circuits.resize(count);
        for (svCircuit& circuit : ret.circuits)
        {
            std::string data;
            svSubcircuitDefinition definition;
            archive >> data >> definition.parameters >> definition.directives;
            loadCircuit(data, circuit);
            circuit.setDefinition(definition);
        }

        size_t flatCount = 0;
        archive >> flatCount;
        if (flatCount > count)
            return invalid();
        for (size_t i=0; i<flatCount; i++)
        {
            size_t index = 0;
            std::string data;
            archive >> index >> data;
            if (index >= count)
                return invalid();
            loadCircuit(data, ret.flatCircuits[index]);
        }

        bool hasView = false;
        svView view;
        archive >> ret.missing >> ret.current >> ret.flat >> hasView >> view.gridSize >> view.center.x >> view.center.y;
        if (ret.missing >= count)
            return invalid();
        constexpr double MAX_POSITION = 1e7;
        if (hasView && view.gridSize > 0 && std::isfinite(view.gridSize) &&
            std::abs(view.center.x) < MAX_POSITION && std::abs(view.center.y) < MAX_POSITION)
            ret.view = view;
    }
    catch (const std::exception&)
    {
        return invalid();
    }
    return ret;
}
