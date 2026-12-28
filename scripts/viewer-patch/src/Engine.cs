using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

namespace MoonlightPatch
{
    // The installer only accepts pinned builds. Deltas are embedded
    // resources, selected only after checking the exact source build and runtime.
    internal static class Bytes
    {
        internal static string Digest(byte[] data)
        {
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(data)).Replace("-", "").ToLowerInvariant();
        }

        internal static string FileDigest(string path)
        {
            using (var input = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(input)).Replace("-", "").ToLowerInvariant();
        }

        internal static byte[] Resource(string name)
        {
            using (var s = Assembly.GetExecutingAssembly().GetManifestResourceStream(name))
            using (var m = new MemoryStream()) {
                if (s == null) throw new InvalidDataException("asset");
                s.CopyTo(m);
                return m.ToArray();
            }
        }

        internal static void WriteNew(string path, byte[] data)
        {
            using (var s = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
                s.Write(data, 0, data.Length);
                s.Flush(true);
            }
        }

        internal static string Contained(string root, string relative)
        {
            string prefix = Path.GetFullPath(root).TrimEnd('\\') + "\\";
            string path = Path.GetFullPath(Path.Combine(prefix, relative.Replace('/', '\\')));
            if (!path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) || relative.Contains(":") ||
                Path.IsPathRooted(relative) || relative.Split('/','\\').Any(n => n == "" || n == ".." || n == "."))
                throw new InvalidDataException("path");
            return path;
        }

        internal static bool Nested(string path, string directory)
        {
            return (Path.GetFullPath(path).TrimEnd('\\') + "\\").StartsWith(
                Path.GetFullPath(directory).TrimEnd('\\') + "\\", StringComparison.OrdinalIgnoreCase);
        }

        internal static void NoLinks(string path)
        {
            string current = Path.GetFullPath(path);
            while (!String.IsNullOrEmpty(current)) {
                if ((File.Exists(current) || Directory.Exists(current)) &&
                    (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                    throw new InvalidDataException("link");
                current = Path.GetDirectoryName(current);
            }
        }

        internal static string VersionOf(string file)
        {
            var item = FileVersionInfo.GetVersionInfo(file);
            return String.Format(CultureInfo.InvariantCulture, "{0}.{1}.{2}.{3}", item.FileMajorPart,
                                 item.FileMinorPart, item.FileBuildPart, item.FilePrivatePart);
        }
    }

    internal static class BinaryDelta
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct Input
        {
            internal IntPtr Pointer;
            internal UIntPtr Length;
            internal int Editable;
        }
        [StructLayout(LayoutKind.Sequential)]
        private struct Output
        {
            internal IntPtr Pointer;
            internal UIntPtr Length;
        }

        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        [DllImport("msdelta.dll", ExactSpelling = true, SetLastError = true)]
        private static extern bool ApplyDeltaB(long flags, Input source, Input delta, out Output result);
        [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
        [DllImport("msdelta.dll", ExactSpelling = true)]
        private static extern bool DeltaFree(IntPtr pointer);

        internal static byte[] Expand(byte[] original, byte[] delta, int expected)
        {
            var a = GCHandle.Alloc(original, GCHandleType.Pinned);
            var b = GCHandle.Alloc(delta, GCHandleType.Pinned);
            try {
                Input source = new Input { Pointer = a.AddrOfPinnedObject(), Length = (UIntPtr)original.Length };
                Input diff = new Input { Pointer = b.AddrOfPinnedObject(), Length = (UIntPtr)delta.Length };
                Output result;
                if (!ApplyDeltaB(0, source, diff, out result))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                try {
                    if (result.Length.ToUInt64() != (ulong)expected || result.Pointer == IntPtr.Zero)
                        throw new InvalidDataException("invalid-size");
                    var data = new byte[expected];
                    Marshal.Copy(result.Pointer, data, 0, expected);
                    return data;
                } finally { DeltaFree(result.Pointer); }
            } finally {
                b.Free();
                a.Free();
            }
        }
    }

    internal sealed class FileRecord
    {
        internal string Mode, Hash, Relative;
        internal int Size;
    }

    internal sealed class Check
    {
        internal string State = "missing";
        internal string Version = "-", Hash = "-", Machine = "-";
        internal long Size;
        internal int Tested;
        internal List<string> Conflicts = new List<string>();
        internal string ErrorCode;
        internal bool Ready { get { return State == "ready" || State == "installed"; } }
        internal string Report()
        {
            // Only fixed fields and paths from our own public release manifest.
            var text = new StringBuilder();
            text.AppendLine("Moonlight V+ | Patch compatibility report v1");
            text.AppendLine("utc=" + DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ", CultureInfo.InvariantCulture));
            text.AppendLine("status=" + State);
            text.AppendLine("stock.version=" + Version);
            text.AppendLine("stock.machine=" + Machine);
            text.AppendLine("stock.bytes=" + Size);
            text.AppendLine("stock.sha256=" + Hash);
            text.AppendLine("patch.version=" + Release.Version);
            text.AppendLine("patch.revision=" + Release.Revision);
            text.AppendLine("patch.upstream=" + Release.Base);
            text.AppendLine("patch.viewer=" + Release.Viewer);
            text.AppendLine("patch.target.sha256=" + Release.TargetHash);
            text.AppendLine("runtime.checked=" + Tested);
            text.AppendLine("runtime.differences=" + Conflicts.Count);
            foreach (string conflict in Conflicts.Take(24)) text.AppendLine("file=" + conflict);
            if (ErrorCode != null) text.AppendLine("error=" + ErrorCode);
            return text.ToString();
        }

        internal void Fail(Exception e)
        {
            State = e is UnauthorizedAccessException ? "access" : "failed";
            ErrorCode = e.GetType().Name + "/" + e.HResult.ToString("X8", CultureInfo.InvariantCulture);
        }
    }

    internal sealed class PatchEngine : IDisposable
    {
        internal const string Executable = "Moonlight.exe";
        // Only upgrade known clients with a verified upstream backup.
        // Never apply the delta to a patched executable.
        private static bool PreviousClient(string digest)
        {
            return digest == "2817ab6023172cbfa51fc6abbc963778585bef2a05125ff622288f0a1f8dd269" || // R3
                   digest == "f115873b6a7f6deaf659f4512fd6b7f4933dae84c4755530c09c30fae6ecb166";   // R4
        }
        internal static string Official { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
                                                            "Moonlight Game Streaming", "Moonlight.exe"); } }
        internal static string ShortVersion { get { return Release.Version.EndsWith(".0") ?
                       Release.Version.Substring(0, Release.Version.Length - 2) : Release.Version; } }
        internal static string Edition { get { return ShortVersion + " R" + Release.Revision; } }
        private readonly ZipArchive archive;
        private readonly List<FileRecord> files = new List<FileRecord>();
        internal PatchEngine()
        {
            var data = Bytes.Resource("payload");
            if (Bytes.Digest(data) != Release.PayloadHash) throw new InvalidDataException("payload");
            archive = new ZipArchive(new MemoryStream(data, false), ZipArchiveMode.Read);
            var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            using (var reader = new StreamReader(archive.GetEntry("files.tsv").Open(), Encoding.UTF8)) {
                string line;
                while ((line = reader.ReadLine()) != null) {
                    string[] part = line.Split('\t');
                    if (part.Length != 4 || !(part[0] == "D" || part[0] == "C" || part[0] == "E") ||
                        !names.Add(part[3])) throw new InvalidDataException("manifest");
                    files.Add(new FileRecord { Mode = part[0], Size = Int32.Parse(part[1], CultureInfo.InvariantCulture),
                                               Hash = part[2], Relative = part[3] });
                }
            }
            if (files.Count != Release.Count || !names.Contains("portable.dat") ||
                files.Single(r => r.Mode == "D").Hash != Release.TargetHash)
                throw new InvalidDataException("manifest");
        }

        public void Dispose() { archive.Dispose(); }

        private byte[] Embedded(string path)
        {
            using (var m = new MemoryStream())
            using (var z = archive.GetEntry(path).Open()) { z.CopyTo(m); return m.ToArray(); }
        }

        private static string MachineType(string path)
        {
            using (var f = new BinaryReader(File.OpenRead(path))) {
                if (f.BaseStream.Length < 64 || f.ReadUInt16() != 0x5a4d) return "invalid";
                f.BaseStream.Position = 0x3c;
                uint offset = f.ReadUInt32();
                if (offset > f.BaseStream.Length - 6) return "invalid";
                f.BaseStream.Position = offset;
                if (f.ReadUInt32() != 0x4550) return "invalid";
                switch(f.ReadUInt16()) {
                    case 0x8664: return "x64";
                    case 0x014c: return "x86";
                    case 0xaa64: return "arm64";
                    default: return "other";
                }
            }
        }

        private static bool ValidFile(string path, FileRecord f)
        {
            FileInfo item = new FileInfo(path);
            return item.Exists && item.Length == f.Size && (item.Attributes & FileAttributes.ReparsePoint) == 0 &&
                   Bytes.FileDigest(path) == f.Hash;
        }

        internal Check Inspect(string path, Action<int> progress)
        {
            var c = new Check();
            if (!File.Exists(path)) return c;
            try {
                string source = Path.GetDirectoryName(Path.GetFullPath(path));
                Bytes.NoLinks(path);
                c.Size = new FileInfo(path).Length;
                if (c.Size > 512L * 1024L * 1024L) { c.State = "unmatched"; return c; }
                c.Hash = Bytes.FileDigest(path);
                c.Machine = MachineType(path);
                if (c.Machine != "invalid") c.Version = Bytes.VersionOf(path);
                if (c.Hash == Release.TargetHash) { c.State = "installed"; return c; }
                if (c.Machine != "x64") { c.State = "platform"; return c; }
                bool upgrade = PreviousClient(c.Hash) && HasBackup(path);
                if ((!upgrade && !Release.Supported.Contains(c.Hash)) || c.Version != Release.Version) {
                    c.State = "unmatched"; return c;
                }
                int n = 0;
                foreach (var f in files) {
                    if (f.Mode == "C") {
                        string src = Bytes.Contained(source, f.Relative);
                        if (!ValidFile(src, f)) c.Conflicts.Add(f.Relative);
                        c.Tested++;
                    }
                    if (progress != null && ++n % 50 == 0) progress(n * 100 / files.Count);
                }
                c.State = c.Conflicts.Count > 0 ? "runtime" : "ready";
                if (progress != null) progress(100);
            }
            catch (Exception e) { c.Fail(e); }
            return c;
        }

        internal static string BackupPath(string path)
        {
            return Path.Combine(Path.GetDirectoryName(Path.GetFullPath(path)), "Moonlight." + Release.Version + ".original.bak");
        }

        internal static bool HasBackup(string path)
        {
            var b=BackupPath(path);
            if(!File.Exists(b))return false;
            Bytes.NoLinks(b);
            return Release.Supported.Contains(Bytes.FileDigest(b));
        }

        internal static bool Running()
        {
            var processes=Process.GetProcessesByName("Moonlight");
            try { return processes.Length>0; }
            finally { foreach(var p in processes)p.Dispose(); }
        }

        // Build a verified temporary sibling, then atomically replace Moonlight.exe.
        // The shell shortcut, registry profile, DLLs and upstream installer are untouched.
        internal int Install(string candidate,bool restore)
        {
            string path=Path.GetFullPath(candidate);
            if (!String.Equals(Path.GetFileName(path),Executable,StringComparison.OrdinalIgnoreCase) ||
                path.StartsWith(@"\\",StringComparison.Ordinal)) return 64;
            Bytes.NoLinks(path);
            var check=Inspect(path,null);
            if (!check.Ready) return 20;
            if (restore && check.State=="ready" && !PreviousClient(check.Hash))return 0;
            if (!restore && check.State=="installed")return 0;
            if (Running())return 23;
            string backup=BackupPath(path);
            Bytes.NoLinks(backup);
            string staging=path+"."+Guid.NewGuid().ToString("N")+".stage";
            string recover=staging+".previous";
            var original=File.ReadAllBytes(path);
            if(Bytes.Digest(original)!=check.Hash)return 20;
            byte[] target;
            if(restore){
                if(!HasBackup(path))return 24;
                target=File.ReadAllBytes(backup);
                if(!Release.Supported.Contains(Bytes.Digest(target)))return 24;
            }else{
                bool upgrade=PreviousClient(check.Hash);
                if(upgrade && !HasBackup(path))return 24;
                var source=upgrade ? File.ReadAllBytes(backup) : original;
                string sourceHash=Bytes.Digest(source);
                if(!Release.Supported.Contains(sourceHash))return 24;
                if(File.Exists(backup) && Bytes.FileDigest(backup)!=sourceHash)return 24;
                target=BinaryDelta.Expand(source,Embedded("delta/"+sourceHash),files.Single(r=>r.Mode=="D").Size);
                if(Bytes.Digest(target)!=Release.TargetHash)return 22;
                if(!File.Exists(backup))Bytes.WriteNew(backup,source);
                if(Bytes.FileDigest(backup)!=sourceHash)return 24;
            }
            string goal=Bytes.Digest(target);
            try {
                Bytes.WriteNew(staging,target);
                if(Bytes.FileDigest(staging)!=goal || Bytes.FileDigest(path)!=check.Hash)return 22;
                if(Running())return 23;
                File.Replace(staging,path,recover);
                try{
                    if(Bytes.FileDigest(path)!=goal || Bytes.FileDigest(recover)!=check.Hash)
                        throw new InvalidDataException("verification");
                } catch {
                    if(File.Exists(recover) && Bytes.FileDigest(recover)==check.Hash)
                        File.Replace(recover,path,null);
                    throw;
                }
                File.Delete(recover);
                return 0;
            } finally {
                if(File.Exists(staging))File.Delete(staging);
            }
        }
    }
}
