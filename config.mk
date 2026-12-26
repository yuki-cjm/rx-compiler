# Fill in these five commands. See README-EN.md or README-ZH.md for details.

# Optional: build your compiler once before testing. Leave empty if prebuilt.
# {runtime} will be linked into every program.
# Write shared runtime assembly there if your IR/CODEGEN output references it.
BUILD = cmake -S . -B build/parser && cmake --build build/parser --target rx-parse

# Required for semantic tests: exit 0 to accept {source}, 1 to reject it.
SEMANTIC = ./build/parser/rx-parse --semantic {source}

# Required for IR tests: write RV32 LLVM IR to {output} (.ll).
IR = ./build/parser/rx-parse --ir {source} -o {output}

# Required for codegen/optimization tests: write RV32IM assembly to {output} (.s).
CODEGEN = ./build/parser/rx-parse --codegen {source} -o {output}

# Required alongside IR/CODEGEN: run the assembly with the BUILD runtime in REIMU.
RUN = xmake run -P vendor/REIMU reimu --memory=256M --stack=1M \
    -f {output},{runtime} -o {stdout} -p {profile} 1>&2
