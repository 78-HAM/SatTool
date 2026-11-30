Place your local FY4_LRIT_KEY.txt in this folder.

Portable Windows package: this folder is next to satdump-ui.exe under resources/fy4.
Windows installer: this folder is under share/satdump/resources/fy4 in the installation directory.
SatDump re-reads the key file when a decode session starts.

Each line contains a key index followed by a colon or equals sign and eight key bytes.
Use index:hex:<16 hexadecimal digits> or index:ascii:<8 characters>.
The hex: and ascii: prefixes can be omitted. A leading # marks a comment.
A file containing a single key without an index can also be used.
UTF-8 and UTF-16 with a byte-order mark are supported.
