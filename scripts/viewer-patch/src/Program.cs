using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Text;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("Moonlight Viewer+ Patch Manager")]
[assembly: AssemblyProduct("Moonlight Viewer+ Patch Manager")]
[assembly: AssemblyDescription("Offline side-by-side update utility for Moonlight Viewer+")]
[assembly: AssemblyVersion("1.0.0.0")]
[assembly: AssemblyFileVersion("1.0.0.0")]

namespace MoonlightPatch
{
    internal sealed class Language
    {
        private Dictionary<string,string> values = new Dictionary<string,string>();
        internal Language(string id)
        {
            if (String.IsNullOrEmpty(id)) id = CultureInfo.CurrentUICulture.Name;
            string tag = id.StartsWith("zh", StringComparison.OrdinalIgnoreCase)
                ? (id.Contains("TW") || id.Contains("HK") || id.Contains("Hant") || id.Contains("MO") ? "zh-TW" : "zh-CN") : "en";
            foreach (var row in Encoding.UTF8.GetString(Bytes.Resource(tag)).TrimStart('\ufeff').Split('\n')) {
                var pair = row.TrimEnd('\r').Split(new[] { '=' },2);
                if (pair.Length == 2) values.Add(pair[0],pair[1].Replace("\\n","\n"));
            }
        }
        internal string this[string key] { get { return values.ContainsKey(key) ? values[key] : key; } }
        internal string Get(string key, params object[] args) { return String.Format(this[key],args); }
    }

    internal static class Program
    {
        internal static int RunCLI(string[] args)
        {
            if (args.Length < 2) return 64;
            var c = new Check();
            try {
                using (var engine = new PatchEngine()) {
                    if (args[0] == "--check" && (args.Length == 2 || args.Length == 3)) c = engine.Inspect(args[1],null);
                    else if (args[0] == "--generate" && (args.Length == 3 || args.Length == 4))
                        c = engine.Generate(args[1], args[2], null);
                    else if (args[0] == "--verify" && args.Length == 2)
                        return engine.Verify(args[1],false) ? 0 : 22;
                    else return 64;
                }
            } catch (Exception e) { c.Fail(e); }
            string report = c.Report();
            if ((args[0]=="--check" && args.Length==3) || (args[0]=="--generate" && args.Length==4)) {
                string output = args[args.Length-1];
                if (!output.EndsWith(".txt",StringComparison.OrdinalIgnoreCase)) return 64;
                Bytes.WriteNew(output,Encoding.UTF8.GetBytes(report));
            }
            Console.Write(report);
            return c.Ready ? 0 : 20;
        }

        [STAThread]
        private static int Main(string[] args)
        {
            try {
                if (args.Length > 0) return RunCLI(args);
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                using (var mutex = new Mutex(false, @"Local\MoonlightViewerPlusPatchManager")) {
                    bool own = false;
                    try { own=mutex.WaitOne(0); } catch (AbandonedMutexException) { own=true; }
                    if (!own) return 0;
                    try { Application.Run(new PanelWindow(new Language(null))); }
                    finally { mutex.ReleaseMutex(); }
                }
                return 0;
            } catch (Exception e) {
                if (args.Length==0) {
                    try { MessageBox.Show(new Language(null)["startup"] + "\n" + e.GetType().Name,
                         "Moonlight Viewer+",MessageBoxButtons.OK,MessageBoxIcon.Warning); } catch { }
                }
                return 21;
            }
        }
    }
}
