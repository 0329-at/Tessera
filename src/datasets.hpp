#ifndef TESSERA_SRC_DATASETS_HPP
#define TESSERA_SRC_DATASETS_HPP

// Three real vocabularies used by the demo and by the dataset benchmarks.
// They are plain constexpr arrays, so a table over them is built during
// constant evaluation like any other.

#include <cstddef>
#include <string_view>
#include <utility>

namespace tessera_datasets {

// Chemical element symbol -> standard atomic weight in unified atomic mass
// units.  Elements without a stable isotope carry the mass number of their
// longest-lived isotope, as is conventional in such tables.
inline constexpr std::pair<std::string_view, double> elements[] = {
    {"H", 1.008},   {"He", 4.0026}, {"Li", 6.94},   {"Be", 9.0122}, {"B", 10.81},
    {"C", 12.011},  {"N", 14.007},  {"O", 15.999},  {"F", 18.998},  {"Ne", 20.180},
    {"Na", 22.990}, {"Mg", 24.305}, {"Al", 26.982}, {"Si", 28.085}, {"P", 30.974},
    {"S", 32.06},   {"Cl", 35.45},  {"Ar", 39.948}, {"K", 39.098},  {"Ca", 40.078},
    {"Sc", 44.956}, {"Ti", 47.867}, {"V", 50.942},  {"Cr", 51.996}, {"Mn", 54.938},
    {"Fe", 55.845}, {"Co", 58.933}, {"Ni", 58.693}, {"Cu", 63.546}, {"Zn", 65.38},
    {"Ga", 69.723}, {"Ge", 72.630}, {"As", 74.922}, {"Se", 78.971}, {"Br", 79.904},
    {"Kr", 83.798}, {"Rb", 85.468}, {"Sr", 87.62},  {"Y", 88.906},  {"Zr", 91.224},
    {"Nb", 92.906}, {"Mo", 95.95},  {"Tc", 98},     {"Ru", 101.07}, {"Rh", 102.91},
    {"Pd", 106.42}, {"Ag", 107.87}, {"Cd", 112.41}, {"In", 114.82}, {"Sn", 118.71},
    {"Sb", 121.76}, {"Te", 127.60}, {"I", 126.90},  {"Xe", 131.29}, {"Cs", 132.91},
    {"Ba", 137.33}, {"La", 138.91}, {"Ce", 140.12}, {"Pr", 140.91}, {"Nd", 144.24},
    {"Pm", 145},    {"Sm", 150.36}, {"Eu", 151.96}, {"Gd", 157.25}, {"Tb", 158.93},
    {"Dy", 162.50}, {"Ho", 164.93}, {"Er", 167.26}, {"Tm", 168.93}, {"Yb", 173.05},
    {"Lu", 174.97}, {"Hf", 178.49}, {"Ta", 180.95}, {"W", 183.84},  {"Re", 186.21},
    {"Os", 190.23}, {"Ir", 192.22}, {"Pt", 195.08}, {"Au", 196.97}, {"Hg", 200.59},
    {"Tl", 204.38}, {"Pb", 207.2},  {"Bi", 208.98}, {"Po", 209},    {"At", 210},
    {"Rn", 222},    {"Fr", 223},    {"Ra", 226},    {"Ac", 227},    {"Th", 232.04},
    {"Pa", 231.04}, {"U", 238.03},
};
inline constexpr std::size_t element_count =
    sizeof(elements) / sizeof(elements[0]);

// RNA codon -> one-letter amino acid code; '*' marks a stop codon.
inline constexpr std::pair<std::string_view, char> codons[] = {
    {"UUU", 'F'}, {"UUC", 'F'}, {"UUA", 'L'}, {"UUG", 'L'},
    {"CUU", 'L'}, {"CUC", 'L'}, {"CUA", 'L'}, {"CUG", 'L'},
    {"AUU", 'I'}, {"AUC", 'I'}, {"AUA", 'I'}, {"AUG", 'M'},
    {"GUU", 'V'}, {"GUC", 'V'}, {"GUA", 'V'}, {"GUG", 'V'},
    {"UCU", 'S'}, {"UCC", 'S'}, {"UCA", 'S'}, {"UCG", 'S'},
    {"CCU", 'P'}, {"CCC", 'P'}, {"CCA", 'P'}, {"CCG", 'P'},
    {"ACU", 'T'}, {"ACC", 'T'}, {"ACA", 'T'}, {"ACG", 'T'},
    {"GCU", 'A'}, {"GCC", 'A'}, {"GCA", 'A'}, {"GCG", 'A'},
    {"UAU", 'Y'}, {"UAC", 'Y'}, {"UAA", '*'}, {"UAG", '*'},
    {"CAU", 'H'}, {"CAC", 'H'}, {"CAA", 'Q'}, {"CAG", 'Q'},
    {"AAU", 'N'}, {"AAC", 'N'}, {"AAA", 'K'}, {"AAG", 'K'},
    {"GAU", 'D'}, {"GAC", 'D'}, {"GAA", 'E'}, {"GAG", 'E'},
    {"UGU", 'C'}, {"UGC", 'C'}, {"UGA", '*'}, {"UGG", 'W'},
    {"CGU", 'R'}, {"CGC", 'R'}, {"CGA", 'R'}, {"CGG", 'R'},
    {"AGU", 'S'}, {"AGC", 'S'}, {"AGA", 'R'}, {"AGG", 'R'},
    {"GGU", 'G'}, {"GGC", 'G'}, {"GGA", 'G'}, {"GGG", 'G'},
};
inline constexpr std::size_t codon_count = sizeof(codons) / sizeof(codons[0]);

// Ticker symbol -> share price.  The symbols are real S&P 500 constituents; the
// prices are illustrative sample values, not market data.
inline constexpr std::pair<std::string_view, double> tickers[] = {
    {"AAPL", 228.35}, {"MSFT", 442.10}, {"AMZN", 213.75}, {"NVDA", 141.90},
    {"GOOGL", 191.45}, {"META", 592.30}, {"BRK.B", 462.80}, {"TSLA", 342.15},
    {"LLY", 792.60},  {"AVGO", 178.40}, {"JPM", 246.85},  {"V", 316.20},
    {"XOM", 118.65},  {"UNH", 583.40},  {"MA", 521.90},  {"PG", 171.30},
    {"JNJ", 154.75},  {"HD", 408.25},   {"MRK", 101.45},  {"COST", 942.70},
    {"ABBV", 176.80}, {"CVX", 159.20},  {"CRM", 336.55},  {"BAC", 46.85},
    {"WMT", 91.40},   {"AMD", 141.25},  {"NFLX", 889.30}, {"KO", 63.15},
    {"PEP", 162.70},  {"TMO", 511.45},  {"LIN", 462.30},  {"ADBE", 489.60},
    {"MCD", 291.85},  {"CSCO", 58.90},  {"ACN", 359.75},  {"ABT", 114.20},
    {"DHR", 231.55},  {"WFC", 74.30},   {"DIS", 113.45},  {"INTC", 23.85},
    {"IBM", 224.60},  {"TXN", 196.40},  {"GE", 178.25},   {"CAT", 396.70},
    {"VZ", 42.15},    {"AXP", 301.90},  {"MS", 131.45},   {"GS", 588.20},
    {"BLK", 1012.40}, {"SCHW", 79.65},  {"NKE", 77.30},   {"PFE", 25.45},
    {"T", 22.80},     {"LOW", 264.15},  {"UNP", 236.80},  {"HON", 221.40},
    {"UPS", 133.75},  {"RTX", 121.90},  {"SPGI", 519.30}, {"BKNG", 5198.00},
    {"SYK", 388.45},  {"TJX", 124.60},  {"C", 71.25},     {"DE", 438.90},
    {"PLTR", 66.85},  {"PANW", 388.20}, {"NOW", 1042.50}, {"INTU", 631.75},
    {"AMAT", 171.30}, {"LRCX", 72.45},  {"KLAC", 631.20}, {"MU", 101.85},
    {"ADI", 218.40},  {"MRVL", 94.65},   {"SNPS", 511.30}, {"CDNS", 301.15},
    {"FTNT", 96.40},  {"CRWD", 351.80},  {"ZS", 201.45},   {"DDOG", 131.20},
    {"TEAM", 258.90}, {"WDAY", 261.35},  {"ADSK", 298.70},  {"ANSS", 342.10},
    {"PTC", 181.65},  {"KEYS", 171.90},  {"TEL", 151.30},   {"APH", 71.85},
    {"GLW", 48.20},   {"HPE", 17.65},    {"HPQ", 34.90},    {"DELL", 131.45},
    {"STX", 101.30},  {"WDC", 68.75},    {"NTAP", 121.60},  {"AKAM", 96.85},
    {"VRSN", 191.20}, {"GPN", 121.45},   {"FIS", 81.30},    {"FI", 238.60},
    {"PYPL", 88.15},  {"SQ", 91.40},     {"COIN", 298.75},  {"HOOD", 41.20},
    {"AXON", 638.40}, {"UBER", 72.85},   {"LYFT", 16.40},   {"DASH", 171.90},
    {"ABNB", 134.25}, {"EXPE", 191.60},  {"BK", 62.30},     {"TRV", 258.40},
    {"ALL", 191.75},  {"PRU", 121.90},   {"MET", 81.65},    {"AFL", 108.30},
    {"PGR", 251.40},  {"CB", 288.15},    {"AIG", 76.85},    {"HIG", 118.20},
    {"CNA", 51.40},   {"L", 88.65},      {"USB", 49.75},    {"PNC", 196.30},
    {"TFC", 43.85},   {"FITB", 44.60},    {"HBAN", 16.90},   {"RF", 24.35},
    {"CFG", 43.20},   {"KEY", 17.85},     {"MTB", 191.45},   {"STI", 84.30},
    {"NTRS", 108.75}, {"BKU", 38.90},     {"ZION", 54.65},
};
inline constexpr std::size_t ticker_count = sizeof(tickers) / sizeof(tickers[0]);

} // namespace tessera_datasets

#endif // TESSERA_SRC_DATASETS_HPP
