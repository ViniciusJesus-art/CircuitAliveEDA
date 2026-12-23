# Cairo release source

The port and its two patches come from microsoft/vcpkg commit
`01e159b519b7e791cc5bb3548663a26d9c0922a3`, `ports/cairo`, under the retained
`LICENSE.vcpkg` (MIT). Cairo itself remains LGPL-2.1-only OR MPL-1.1; the port
installs upstream's license files.

Only acquisition changes: use the Cairo 1.18.4 release tarball at
https://cairographics.org/releases/cairo-1.18.4.tar.xz, with a pinned SHA-512,
instead of the GitLab-generated source archive whose downloaded bytes failed
verification in Actions run 51378959890. Do not update a checksum to accept an
unexpected response or disable verification. Both retained patches were checked
against this release archive. Native MSVC compilation is still checked in CI.
