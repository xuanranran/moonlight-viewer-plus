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
    // This program never opens an upstream file for writing. Deltas are embedded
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
        internal bool Ready { get { return State == "ready" || State == "built" || State == "exists"; } }
        internal string Report()
        {
            // Only fixed fields and paths from our own public release manifest.
            var text = new StringBuilder();
            text.AppendLine("Moonlight Viewer+ | Patch compatibility report v1");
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
        internal const string Executable = "MoonlightViewerPlus.exe";
        internal static string Root { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                                                    "Programs", "Moonlight Viewer Plus"); } }
        internal static string OutputFolder { get { return Path.Combine(Root, "Versions", Release.Version + "-" + Release.TargetHash.Substring(0,12)); } }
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
                if (c.Hash == Release.TargetHash) { c.State = "viewer"; return c; }
                if (c.Machine != "x64") { c.State = "platform"; return c; }
                if (!Release.Supported.Contains(c.Hash) || c.Version != Release.Version) {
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

        internal bool Verify(string folder, bool fresh)
        {
            if (!Directory.Exists(folder)) return false;
            Bytes.NoLinks(folder);
            foreach (var f in files) {
                // The app refreshes its public gamepad mapping database after a launch.
                if (!fresh && f.Relative == "gamecontrollerdb.txt") continue;
                if (!ValidFile(Bytes.Contained(folder, f.Relative), f)) return false;
            }
            return true;
        }

        internal Check Generate(string path, string folder, Action<int> progress)
        {
            Check c = Inspect(path, progress == null ? null : (Action<int>)(p => progress(p / 4)));
            if (!c.Ready) return c;
            string staging = null;
            var written = new List<string>();
            var dirs = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            try {
                string srcDir = Path.GetDirectoryName(Path.GetFullPath(path));
                folder = Path.GetFullPath(folder).TrimEnd('\\');
                if (Bytes.Nested(folder,srcDir) || Bytes.Nested(srcDir,folder)) { c.State = "unsafe"; return c; }
                Bytes.NoLinks(folder);
                if (Directory.Exists(folder) || File.Exists(folder)) {
                    c.State = Verify(folder,false) ? "exists" : "occupied";
                    return c;
                }
                string parent = Path.GetDirectoryName(folder);
                Directory.CreateDirectory(parent);
                Bytes.NoLinks(parent);
                staging = Bytes.Contained(parent, ".viewer-build-" + Guid.NewGuid().ToString("N"));
                if (Directory.Exists(staging)) throw new IOException("collision");
                Directory.CreateDirectory(staging);
                dirs.Add(staging);
                var baseData = File.ReadAllBytes(path);
                if (Bytes.Digest(baseData) != c.Hash) throw new InvalidDataException("source-changed");
                int n = 0;
                foreach (FileRecord f in files) {
                    string dest = Bytes.Contained(staging, f.Relative);
                    string directory = Path.GetDirectoryName(dest);
                    if (!dirs.Contains(directory)) {
                        Directory.CreateDirectory(directory);
                        Bytes.NoLinks(directory);
                        for (var d = directory; d != staging; d = Path.GetDirectoryName(d)) dirs.Add(d);
                    }
                    byte[] data;
                    switch (f.Mode) {
                        case "D":
                            data = BinaryDelta.Expand(baseData, Embedded("delta/" + c.Hash), f.Size); break;
                        case "C":
                            data = File.ReadAllBytes(Bytes.Contained(srcDir, f.Relative)); break;
                        default:
                            data = Embedded("files/" + f.Relative); break;
                    }
                    if (data.Length != f.Size || Bytes.Digest(data) != f.Hash)
                        throw new InvalidDataException("mismatch");
                    written.Add(dest);
                    Bytes.WriteNew(dest, data);
                    if (progress != null && ++n % 25 == 0) progress(25 + n * 65 / files.Count);
                }
                if (!Verify(staging,true) || Bytes.FileDigest(path) != c.Hash)
                    throw new InvalidDataException("verification");
                if (progress != null) progress(97);
                // Directory.Move refuses to replace an existing directory. A running
                // client and its portable profile are never updated in place.
                Directory.Move(staging, folder);
                staging = null;
                c.State = "built";
                if (progress != null) progress(100);
            } catch (Exception e) {
                c.Fail(e);
            } finally {
                if (staging != null) {
                    // Only remove names from this build attempt. Never recursively
                    // remove an existing install, even if verification failed.
                    foreach (var item in written) {
                        try { if (Bytes.Nested(item,staging)) { Bytes.NoLinks(item); File.Delete(item); } } catch { }
                    }
                    foreach (var d in dirs.OrderByDescending(p => p.Length)) {
                        try { if (Bytes.Nested(d,staging)) { Bytes.NoLinks(d); Directory.Delete(d,false); } } catch { }
                    }
                }
            }
            return c;
        }
    }
}
