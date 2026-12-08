#!/usr/bin/env python3
"""p37: FPaths::GetExtension and FPaths::GetPath in the SimShim Core shim (the commandlet's -Out flag uses them). Idempotent."""
import sys, os
p = os.path.join(sys.argv[1], 'Tools/SimShim/shim/include/CoreMinimal.h')
s = open(p, newline='').read(); crlf = '\r\n' in s; s = s.replace('\r\n', '\n')
if 'GetExtension' in s: print('p37: already applied'); sys.exit(0)
old = "\tstatic bool FileExists(const FString& P);\n\tstatic bool DirectoryExists(const FString& P);\n};"
if old not in s: sys.exit('p37: anchor not found')
new = '''\tstatic FString GetExtension(const FString& P)
\t{
\t\tconst FString Clean = GetCleanFilename(P);
\t\tint32 Dot;
\t\treturn Clean.FindLastChar('.', Dot) ? Clean.Mid(Dot + 1) : FString();
\t}
\tstatic FString GetPath(const FString& P)
\t{
\t\tconst std::string& S = P.Std();
\t\tconst auto Slash = S.find_last_of("/\\\\");
\t\treturn FString(Slash == std::string::npos ? std::string() : S.substr(0, Slash));
\t}
''' + old
s = s.replace(old, new)
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', newline='').write(s); print('p37: applied')
