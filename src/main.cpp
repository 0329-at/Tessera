// A short tour of Tessera over three real vocabularies: chemical elements, RNA
// codons and stock tickers.  Every table is solved during constant evaluation;
// main() only performs lookups and formats results with std::print.
#include <tessera/tessera.hpp>

#include "datasets.hpp"

#include <array>
#include <cstddef>
#include <print>
#include <string>
#include <string_view>

using namespace std::literals;
using namespace tessera_datasets;

// One table per vocabulary.  N is deduced from the array; the PHastR layout
// (seeds, levels and remap) is solved automatically at compile time.
inline constexpr auto atomic_mass = tessera::make_map(elements);
inline constexpr auto codon_table = tessera::make_map(codons);
inline constexpr auto ticker_price = tessera::make_map(tickers);

// Everything is decided at compile time: these are not runtime assertions.
static_assert(atomic_mass.size() == element_count);
static_assert(atomic_mass.at("Fe"sv) == 55.845);
static_assert(atomic_mass.at("U"sv) == 238.03);
static_assert(atomic_mass.find("Xx"sv) == atomic_mass.end());

static_assert(codon_table.size() == 64);
static_assert(codon_table.at("AUG"sv) == 'M');   // start codon
static_assert(codon_table.at("UAA"sv) == '*');   // stop codon
static_assert(codon_table.find("AUGC"sv) == codon_table.end());

static_assert(ticker_price.at("MSFT"sv) == 442.10);
static_assert(ticker_price.contains("BRK.B"sv));  // a key with a dot in it
static_assert(!ticker_price.contains("NOPE"sv));

// A miss is reported as a miss; the table never invents an entry.
consteval bool unknown_element_is_absent() {
    try {
        (void)atomic_mass.at("Xx"sv);
    } catch (const tessera::out_of_range&) {
        return true;
    }
    return false;
}
static_assert(unknown_element_is_absent());

// Translate an mRNA sequence one codon at a time.
std::string translate(std::string_view mrna) {
    std::string protein;
    for (std::size_t at = 0; at + 3 <= mrna.size(); at += 3) {
        const auto it = codon_table.find(mrna.substr(at, 3));
        if (it == codon_table.end()) return protein + '?';
        if (it->second == '*') break;
        protein += it->second;
    }
    return protein;
}

int main() {
    std::print("atomic mass ({} elements, {} metadata bytes)\n", atomic_mass.size(),
               decltype(atomic_mass)::metadata_bytes);
    for (std::string_view symbol : {"Fe"sv, "Au"sv, "Xx"sv}) {
        if (const auto it = atomic_mass.find(symbol); it != atomic_mass.end())
            std::print("  {:>2} -> {} u\n", symbol, it->second);
        else
            std::print("  {:>2} -> unknown element\n", symbol);
    }

    std::print("\ntranslation ({} codons, {} metadata bytes)\n", codon_table.size(),
               decltype(codon_table)::metadata_bytes);
    // AUG UUU UGG UAA -> Met-Phe-Trp, then stop.
    std::print("  AUG UUU UGG UAA -> {}\n", translate("AUGUUUUGGUAA"sv));
    std::print("  AUGAUG -> {}\n", translate("AUGAUG"sv));

    std::print("\ntickers ({} symbols, {} metadata bytes)\n", ticker_price.size(),
               decltype(ticker_price)::metadata_bytes);
    // An owning query type: lookup does not allocate.
    const std::string symbol = "NVDA";
    for (std::string_view query : {std::string_view{symbol}, "MSFT"sv, "NOPE"sv}) {
        if (const auto it = ticker_price.find(query); it != ticker_price.end())
            std::print("  {:<6} -> {:.2f}\n", query, it->second);
        else
            std::print("  {:<6} -> not listed\n", query);
    }

    const auto copy = ticker_price;
    std::print("\ncopy compares equal: {}\n", copy == ticker_price ? "yes" : "no");
    std::print("entries: {} + {} + {}\n", atomic_mass.size(), codon_table.size(),
               ticker_price.size());
}
