#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Writes the files the codec2 build generates (third_party/codec2/generated): the codebook
# tables, made by codec2's own generate_codebook from src/codebook/*.txt as its CMakeLists.txt
# does, and codec2/version.h from cmake/version.h.in (version 1.2.0). They are checked in so
# the Android build needs no program run on the build machine.
#   scripts/codec2_generated.sh          rewrite them
#   scripts/codec2_generated.sh --check  compare only (tests/run_all.sh m17)
set -e -o pipefail
C2=$(cd "$(dirname "$0")/../third_party/codec2" && pwd)
OUT=$C2/generated
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
${CC:-cc} -O2 -o "$TMP/generate_codebook" "$C2/src/generate_codebook.c" -lm
mkdir -p "$TMP/codec2"
cd "$C2"
D=src/codebook
gen() { "$TMP/generate_codebook" "$@"; }
gen lsp_cb $D/lsp1.txt $D/lsp2.txt $D/lsp3.txt $D/lsp4.txt $D/lsp5.txt $D/lsp6.txt $D/lsp7.txt $D/lsp8.txt $D/lsp9.txt $D/lsp10.txt > "$TMP/codebook.c"
gen lsp_cbd $D/dlsp1.txt $D/dlsp2.txt $D/dlsp3.txt $D/dlsp4.txt $D/dlsp5.txt $D/dlsp6.txt $D/dlsp7.txt $D/dlsp8.txt $D/dlsp9.txt $D/dlsp10.txt > "$TMP/codebookd.c"
gen lsp_cbjmv $D/lspjmv1.txt $D/lspjmv2.txt $D/lspjmv3.txt > "$TMP/codebookjmv.c"
gen ge_cb $D/gecb.txt > "$TMP/codebookge.c"
gen newamp1vq_cb $D/train_120_1.txt $D/train_120_2.txt > "$TMP/codebooknewamp1.c"
gen newamp1_energy_cb $D/newamp1_energy_q.txt > "$TMP/codebooknewamp1_energy.c"
sed -e 's/@CODEC2_VERSION_MAJOR@/1/' -e 's/@CODEC2_VERSION_MINOR@/2/' \
    -e 's|^#cmakedefine CODEC2_VERSION_PATCH .*|/* #undef CODEC2_VERSION_PATCH */|' \
    -e 's/@CODEC2_VERSION@/1.2.0/' cmake/version.h.in > "$TMP/codec2/version.h"
FILES="codebook.c codebookd.c codebookjmv.c codebookge.c codebooknewamp1.c codebooknewamp1_energy.c codec2/version.h"
if [ "${1:-}" = "--check" ]; then
  for f in $FILES; do cmp -s "$TMP/$f" "$OUT/$f" || { echo "third_party/codec2/generated/$f differs from what scripts/codec2_generated.sh makes"; exit 1; }; done
  echo "codec2: generated files match their sources"
else
  mkdir -p "$OUT/codec2"
  for f in $FILES; do cp "$TMP/$f" "$OUT/$f"; done
fi
