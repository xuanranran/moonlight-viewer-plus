using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;

namespace MoonlightPatch
{
    // Activation only changes the user's Viewer+ shortcut. The upstream
    // Moonlight shortcut and its registry profile are not part of this class.
    internal sealed class SideBySide
    {
        internal const string LinkName = "Moonlight Viewer+.lnk";
        internal readonly string LinkPath;
        private readonly string history;
        private readonly string installation;
        private readonly Func<bool> running;
        internal string Target { get { return Path.Combine(installation, PatchEngine.Executable); } }

        internal SideBySide(string desktop, string data, string output, Func<bool> isRunning)
        {
            LinkPath = Path.Combine(desktop,LinkName);
            history = Path.Combine(data,"previous-viewer.txt");
            installation = output;
            running = isRunning;
        }
        internal static SideBySide Standard()
        {
            return new SideBySide(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
                                  PatchEngine.Root,PatchEngine.OutputFolder,Running);
        }

        private static string Shortcut(string file, string target)
        {
            dynamic shell = null, link = null;
            try {
                shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell", true));
                link = shell.CreateShortcut(file);
                if (target != null) {
                    link.TargetPath = target;
                    link.Arguments = "";
                    link.WorkingDirectory = Path.GetDirectoryName(target);
                    link.IconLocation = target + ",0";
                    link.Description = "Moonlight Viewer+";
                    link.WindowStyle = 1;
                    link.Save();
                }
                if (!String.IsNullOrEmpty((string)link.Arguments)) return "";
                return (string)link.TargetPath;
            } finally {
                if (link != null) Marshal.FinalReleaseComObject(link);
                if (shell != null) Marshal.FinalReleaseComObject(shell);
            }
        }

        internal string Current()
        {
            if (!File.Exists(LinkPath)) return "";
            try { return Shortcut(LinkPath,null) ?? ""; }
            catch { return ""; }
        }

        internal static bool Same(string first, string second)
        {
            return !String.IsNullOrEmpty(first) && !String.IsNullOrEmpty(second) &&
                String.Equals(Path.GetFullPath(first), Path.GetFullPath(second), StringComparison.OrdinalIgnoreCase);
        }

        internal static bool Recognized(string exe)
        {
            try {
                return File.Exists(exe) && Path.GetFileName(exe).Equals(PatchEngine.Executable, StringComparison.OrdinalIgnoreCase) &&
                    File.Exists(Path.Combine(Path.GetDirectoryName(exe), "portable.dat")) &&
                    FileVersionInfo.GetVersionInfo(exe).ProductName == "Moonlight Viewer+";
            } catch { return false; }
        }

        internal static bool Running()
        {
            var programs = Process.GetProcessesByName(Path.GetFileNameWithoutExtension(PatchEngine.Executable));
            try { return programs.Length > 0; }
            finally { foreach (var process in programs) process.Dispose(); }
        }

        internal string Previous()
        {
            if (!File.Exists(history)) return "";
            try {
                string[] rows = File.ReadAllLines(history, Encoding.UTF8);
                if (rows.Length == 3 && Same(rows[0], Current()) && Recognized(rows[1]) && Bytes.FileDigest(rows[1]) == rows[2])
                    return rows[1];
            } catch { }
            return "";
        }

        private static void Store(string path, byte[] bytes)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temporary = path + "." + Guid.NewGuid().ToString("N") + ".new";
            Bytes.WriteNew(temporary,bytes);
            if (File.Exists(path)) File.Replace(temporary,path,null);
            else File.Move(temporary,path);
        }

        private static void CarryProfile(string oldFolder, string folder)
        {
            if (string.IsNullOrEmpty(oldFolder)) return;
            // Never copy a source installation, its cached binary content or a
            // second copy of the identity into the patch / report / shortcut.
            string[] names = { "device-local/window-placement.ini",
                               "device-local/overlay-button-placement.ini",
                               "Moonlight Viewer Plus/MoonlightViewerPlus.ini" };
            if (File.Exists(Bytes.Contained(folder,names[2]))) return;
            foreach (string item in names) {
                string src = Bytes.Contained(oldFolder,item);
                string dst = Bytes.Contained(folder,item);
                if (!File.Exists(src) || File.Exists(dst)) continue;
                Bytes.NoLinks(src);
                Bytes.NoLinks(dst);
                if (new FileInfo(src).Length > 32L * 1024 * 1024) throw new InvalidDataException("profile");
                Directory.CreateDirectory(Path.GetDirectoryName(dst));
                string tmp = dst+"."+Guid.NewGuid().ToString("N")+".new";
                try {
                    File.Copy(src,tmp,false);
                    if (Bytes.FileDigest(src) != Bytes.FileDigest(tmp)) throw new IOException("copy");
                    File.Move(tmp,dst);
                } finally { if (File.Exists(tmp)) File.Delete(tmp); }
            }
        }

        internal string Switch(PatchEngine engine, bool previous, bool carry)
        {
            if (running()) return "running";
            string now = Current();
            if (File.Exists(LinkPath) && !Recognized(now)) return "foreign";
            string target = previous ? Previous() : Target;
            if (String.IsNullOrEmpty(target) || !Recognized(target)) return "absent";
            if (Same(now,target)) return "active";
            if (!previous && !engine.Verify(installation,false)) return "damaged";
            string saved = File.Exists(LinkPath) ? Bytes.FileDigest(LinkPath) : "";
            if (!previous && carry && Recognized(now))
                CarryProfile(Path.GetDirectoryName(now), installation);
            if (running()) return "running";
            string temp = Path.Combine(Path.GetDirectoryName(LinkPath), "Viewer-"+Guid.NewGuid().ToString("N")+".lnk");
            string old = null;
            if (!String.IsNullOrEmpty(now))
                old = target + "\n" + now + "\n" + Bytes.FileDigest(now) + "\n";
            try {
                if (!Same(Shortcut(temp,target),target) || !Same(Shortcut(temp,null),target))
                    throw new IOException("shortcut");
                if (saved != (File.Exists(LinkPath) ? Bytes.FileDigest(LinkPath) : "")) return "foreign";
                if (saved.Length > 0) {
                    string previousHistory = File.Exists(history) ? File.ReadAllText(history, Encoding.UTF8) : "";
                    Store(history, Encoding.UTF8.GetBytes(old));
                    try { File.Replace(temp,LinkPath,null); }
                    catch {
                        Store(history,Encoding.UTF8.GetBytes(previousHistory));
                        throw;
                    }
                } else File.Move(temp,LinkPath);
                return previous ? "restored" : "activated";
            } finally { if (File.Exists(temp)) File.Delete(temp); }
        }
    }
}
