#pragma once
#include <cstddef>
#include <stdexcept>
#include <string>

namespace OpenWifi::WifiClientBatchSQL {
    // Only trusted schema fragments from the ORM are accepted here. All client
    // values are bound separately using Poco's tuple bindings.
    inline std::string Build(const std::string &table, const std::string &fields,
                             const std::string &tuple, std::size_t rows) {
        if (!rows || rows > 64) throw std::invalid_argument("invalid client history batch size");
        std::string sql = "insert into " + table + " ( " + fields + " ) values ";
        for (std::size_t i = 0; i < rows; ++i) {
            if (i) sql += ", ";
            sql += tuple;
        }
        return sql;
    }
}
