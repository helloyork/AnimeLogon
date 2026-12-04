# Public Suffix List

Source: https://publicsuffix.org/list/public_suffix_list.dat
Version: 2026-11-29_08-21-45_UTC (commit a41d76414645d0089818616ea680f45238f35c83)
SHA-256 of the file as downloaded (LF line endings, 346203 bytes):
ea32cc08a4ce51c987b1f52d548ebb2c331c168c001b2a406b89104eebb66c19
License: Mozilla Public License 2.0; see LICENSE.

public_suffix_list.dat is the file unchanged (Git may give it CRLF line endings in a working tree).
The build keeps its rules, without the comments, inside the programs that check a component's
network list (common/CMakeLists.txt, common/src/psl.cpp): a wildcard such as `*.example.com` must
stand for the subdomains of one registrable domain, never for a whole public suffix such as
`*.com`, `*.co.uk` or `*.github.io`.
