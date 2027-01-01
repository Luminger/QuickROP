# QuickJS debugger script

Minecraft 1.18.12 evaluates this TypeScript script through its debugger. The Switch sender uses it
to stage payload bytes, check their SHA-256, and retain the Latin1 strings used by the native chain.
The local Rust checkout builds from the same source, not a second copy.

`make switch` builds the script and stages static RomFS assets under `build/romfs/` before the C++
app. Run `npm ci` and `npm run check` to typecheck, lint, test, and generate
`build/romfs/quickjs/bundle.js`. The generated RomFS is ignored by Git. If the script changes,
check its output, update the pinned SHA-256 in `source/exploit_payload.cpp`, and rerun host tests.
The script contains no Nintendo executable or update bytes.
