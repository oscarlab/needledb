#include "core/compressible_value_corpus.h"
#include "util/random.h"

#include <snappy.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>

namespace {

std::string BuildUpstreamReferenceCorpus() {
  ROCKSDB_NAMESPACE::Random random(301U);
  std::string corpus;
  corpus.reserve(ycsbc::value_generator::kCompressible50CorpusBytes);
  while (corpus.size() <
         ycsbc::value_generator::kCompressible50CorpusBytes) {
    const std::string raw = random.RandomString(
        ycsbc::value_generator::kCompressible50RawBytes);
    for (std::size_t i = 0;
         i < ycsbc::value_generator::kCompressible50PieceBytes &&
         corpus.size() <
             ycsbc::value_generator::kCompressible50CorpusBytes;
         ++i) {
      corpus.push_back(
          raw[i % ycsbc::value_generator::kCompressible50RawBytes]);
    }
  }
  return corpus;
}

void MeasureChunks(const std::string &corpus, std::size_t chunk_bytes) {
  std::size_t input_bytes = 0;
  std::size_t compressed_bytes = 0;
  std::string compressed;
  for (std::size_t offset = 0; offset < corpus.size(); offset += chunk_bytes) {
    const std::size_t bytes =
        std::min(chunk_bytes, corpus.size() - offset);
    snappy::Compress(corpus.data() + offset, bytes, &compressed);
    input_bytes += bytes;
    compressed_bytes += compressed.size();
  }

  const double stored_fraction =
      static_cast<double>(compressed_bytes) / input_bytes;
  std::cout << "chunk_bytes=" << chunk_bytes
            << " input_bytes=" << input_bytes
            << " compressed_bytes=" << compressed_bytes
            << " stored_fraction=" << std::fixed << std::setprecision(6)
            << stored_fraction
            << " compression_factor=" << (1.0 / stored_fraction) << '\n';
}

uint64_t Fnv1a64(const std::string &value) {
  uint64_t hash = 1469598103934665603ULL;
  for (unsigned char byte : value) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  return hash;
}

}  // namespace

int main() {
  const std::string &corpus =
      ycsbc::value_generator::SharedCompressible50Corpus();
  const std::string reference = BuildUpstreamReferenceCorpus();
  if (corpus != reference) {
    std::cerr << "generated corpus differs from upstream RocksDB" << '\n';
    return 1;
  }
  std::cout << "target_fraction="
            << ycsbc::value_generator::kCompressible50TargetRatio
            << " corpus_bytes=" << corpus.size()
            << " upstream_byte_match=1"
            << " fnv1a64=0x" << std::hex << Fnv1a64(corpus) << std::dec
            << '\n';
  MeasureChunks(corpus, 1024);
  MeasureChunks(corpus, 4096);
  MeasureChunks(corpus, 32768);
  MeasureChunks(corpus, corpus.size());
  return 0;
}
