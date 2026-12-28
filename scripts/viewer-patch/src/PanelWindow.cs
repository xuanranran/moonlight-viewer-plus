using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Diagnostics;
using System.IO;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace MoonlightPatch
{
    internal static class PaintKit
    {
        internal static readonly Color Surface = Color.FromArgb(13,20,29);
        internal static readonly Color Pane = Color.FromArgb(22,33,46);
        internal static readonly Color Line = Color.FromArgb(47,64,82);
        internal static readonly Color Ink = Color.FromArgb(239,245,252);
        internal static readonly Color Dim = Color.FromArgb(164,184,204);
        internal static readonly Color Accent = Color.FromArgb(95,233,203);
        internal static readonly Color Warning = Color.FromArgb(255,192,110);
        internal static void Box(Graphics g, RectangleF rect, float radius, Color fill, Color edge)
        {
            float d = radius * 2;
            using (var a = new GraphicsPath()) {
                a.AddArc(rect.X,rect.Y,d,d,180,90);
                a.AddArc(rect.Right-d,rect.Y,d,d,270,90);
                a.AddArc(rect.Right-d,rect.Bottom-d,d,d,0,90);
                a.AddArc(rect.X,rect.Bottom-d,d,d,90,90);
                a.CloseFigure();
                using (var b = new SolidBrush(fill)) g.FillPath(b,a);
                if (edge.A>0) using (var pen = new Pen(edge,1)) g.DrawPath(pen,a);
            }
        }
    }

    internal sealed class ActionButton : Button
    {
        internal bool Primary;
        internal bool Quiet;
        private bool hover, down;
        internal ActionButton()
        {
            Cursor = Cursors.Hand;
            FlatStyle = FlatStyle.Flat;
            FlatAppearance.BorderSize = 0;
            SetStyle(ControlStyles.AllPaintingInWmPaint|ControlStyles.OptimizedDoubleBuffer|ControlStyles.UserPaint,true);
        }
        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); hover=true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover=down=false; Invalidate(); }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); down=true; Invalidate(); }
        protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); down=false; Invalidate(); }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g=e.Graphics;
            g.SmoothingMode=SmoothingMode.AntiAlias;
            g.Clear(BackColor);
            Color fill = Primary ? PaintKit.Accent : Quiet ? BackColor : Color.FromArgb(30,45,62);
            Color fg = Primary ? PaintKit.Surface : Quiet ? PaintKit.Accent : PaintKit.Ink;
            Color stroke = Primary || Quiet ? Color.Transparent : Color.FromArgb(57,78,99);
            if (!Enabled) { fill=Quiet ? BackColor : Color.FromArgb(24,35,47); fg=Color.FromArgb(115,134,154); stroke=Color.Transparent; }
            else if(down) fill=ControlPaint.Dark(fill,.08f);
            else if(hover) fill=Primary ? Color.FromArgb(130,249,221) : Color.FromArgb(42,62,81);
            if(Focused && ShowFocusCues) stroke=Primary?Color.White:PaintKit.Accent;
            PaintKit.Box(g,new RectangleF(1,1,Width-2,Height-2),Height*.21f,fill,stroke);
            TextRenderer.DrawText(g,Text,Font,ClientRectangle,fg,TextFormatFlags.HorizontalCenter|
                TextFormatFlags.VerticalCenter|TextFormatFlags.NoPrefix|TextFormatFlags.SingleLine);
        }
    }

    internal sealed class PanelWindow : Form
    {
        private readonly Language loc;
        private readonly SideBySide pair;
        private readonly float factor;
        private string input;
        private Check status = new Check();
        private string view = "checking";
        private int percent;
        private bool busy, verified, current;
        private Label heading, detail, stockInfo, stockPath, destInfo, destPath, tip;
        private CheckBox carry;
        private ActionButton browse, folder, report, verify, change, previous;
        private ToolTip details = new ToolTip();
        private static Color Clean = Color.FromArgb(17,45,48);
        private static Color Problem = Color.FromArgb(50,38,32);

        internal PanelWindow(Language language)
        {
            loc = language;
            pair=SideBySide.Standard();
            input=PatchEngine.Official;
            AutoScaleMode=AutoScaleMode.None;
            using(var canvas=Graphics.FromHwnd(IntPtr.Zero)) {
                var area=Screen.PrimaryScreen.WorkingArea;
                factor=Math.Min(canvas.DpiX/96f,
                    Math.Min((area.Width-46)/760f,(area.Height-98)/568f));
                factor=Math.Max(factor,.78f);
            }
            BackColor=PaintKit.Surface;
            ForeColor=PaintKit.Ink;
            StartPosition=FormStartPosition.CenterScreen;
            FormBorderStyle=FormBorderStyle.FixedSingle;
            MaximizeBox=false;
            Text="Moonlight Viewer+   ·   "+loc["title"];
            Icon=Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            DoubleBuffered=true;
            ClientSize=new Size(U(760),U(568));

            LabelText("Moonlight Viewer+",76,18,270,36,20,true,PaintKit.Ink,BackColor);
            LabelText(loc["title"],78,51,305,21,13,false,PaintKit.Dim,BackColor);
            var tag=LabelText(loc.Get("buildTag",PatchEngine.Edition),526,29,198,31,13,true,
                              PaintKit.Accent,Color.FromArgb(20,49,51));
            tag.TextAlign=ContentAlignment.MiddleCenter;
            heading=LabelText("",95,100,615,38,22,true,PaintKit.Ink,Clean);
            detail=LabelText("",96,141,618,42,14,false,PaintKit.Dim,Clean);

            stockInfo=LabelText("",53,226,510,32,16,true,PaintKit.Ink,PaintKit.Pane);
            stockPath=LabelText("",53,258,510,24,13,false,PaintKit.Dim,PaintKit.Pane);
            destInfo=LabelText("",53,308,510,32,16,true,PaintKit.Ink,PaintKit.Pane);
            destPath=LabelText("",53,340,510,24,13,false,PaintKit.Dim,PaintKit.Pane);
            browse=ButtonAt("location",577,235,133,38,PaintKit.Pane);
            folder=ButtonAt("folder",577,318,133,38,PaintKit.Pane);
            tip=LabelText("",30,394,704,42,14,false,PaintKit.Dim,BackColor);
            carry = new CheckBox { Checked=true, AutoSize=false, ForeColor=PaintKit.Ink, BackColor=BackColor,
               Font=TextFont(14,false), Text=loc["carry"], UseVisualStyleBackColor=false,
               Bounds=Rect(32,395,694,40), Visible=false, Cursor=Cursors.Hand };
            Controls.Add(carry);
            previous=ButtonAt("restore",26,455,145,45,BackColor); previous.Quiet=true;
            report=ButtonAt("report",220,455,171,45,BackColor);
            verify=ButtonAt("check",400,455,146,45,BackColor);
            change=ButtonAt("build",555,455,177,45,BackColor);change.Primary=true;
            LabelText(loc["privacy"],30,514,696,35,12,false,PaintKit.Dim,BackColor);
            details.AutoPopDelay=12000;
            browse.Click+=(s,e)=>PickInput();
            verify.Click+=(s,e)=>Scan(false);
            report.Click+=(s,e)=>Export();
            previous.Click+=(s,e)=>Switch(true);
            folder.Click+=(s,e)=>OpenDirectory();
            change.Click+=(s,e)=>Execute();
            FormClosing+=(s,e)=>{ if (busy && view=="generating" && e.CloseReason==CloseReason.UserClosing) e.Cancel=true; };
            FormClosed+=(s,e)=>details.Dispose();
            Shown+=(s,e)=>Scan(false);
        }

        private int U(int n) { return (int)Math.Round(n*factor); }
        private Rectangle Rect(int x,int y,int w,int h) { return new Rectangle(U(x),U(y),U(w),U(h)); }
        private Font TextFont(int px,bool strong)
        {
            return new Font("Microsoft YaHei UI",px*factor,strong?FontStyle.Bold:FontStyle.Regular,GraphicsUnit.Pixel);
        }
        private Label LabelText(string text,int x,int y,int w,int h,int px,bool bold,Color color,Color back)
        {
            var label=new Label { Text=text, AutoSize=false, TextAlign=ContentAlignment.MiddleLeft,
               AutoEllipsis=true, UseMnemonic=false, Font=TextFont(px,bold), Bounds=Rect(x,y,w,h),
               ForeColor=color, BackColor=back };
            Controls.Add(label);
            return label;
        }
        private ActionButton ButtonAt(string key,int x,int y,int w,int h,Color backing)
        {
            var button=new ActionButton { Text=loc[key], BackColor=backing, Font=TextFont(14,true), Bounds=Rect(x,y,w,h) };
            Controls.Add(button);
            return button;
        }
        private void LocationLabel(Label label, string path)
        {
            label.Text=path;
            details.SetToolTip(label,path);
        }
        private bool Success { get { return busy || view=="ready" || view=="built" || view=="active"; } }
        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            Graphics g=e.Graphics;
            g.ScaleTransform(factor,factor);
            g.SmoothingMode=SmoothingMode.AntiAlias;
            Color accent=Success?PaintKit.Accent:PaintKit.Warning;
            using (Brush light=new SolidBrush(PaintKit.Accent))
            using (Brush dark=new SolidBrush(BackColor)) {
                g.FillEllipse(light,30,27,34,34);
                g.FillEllipse(dark,41,20,30,30);
                g.FillPolygon(light,new PointF[]{new PointF(57,22),new PointF(59,30),new PointF(66,32),
                    new PointF(59,34),new PointF(57,41),new PointF(55,34),new PointF(48,32),new PointF(55,30)});
            }
            PaintKit.Box(g,new RectangleF(28,88,704,108),16,Success?Clean:Problem,
                        Success?Color.FromArgb(35,79,78):Color.FromArgb(104,72,41));
            using(var pen=new Pen(accent,2.4f)) {
                pen.StartCap=pen.EndCap=LineCap.Round;
                if(busy) g.DrawArc(pen,51,110,26,26,-78,255);
                else {
                    g.DrawEllipse(pen,51,110,26,26);
                    if(Success)g.DrawLines(pen,new[]{new PointF(58,123),new PointF(62,127),new PointF(70,119)});
                    else {g.DrawLine(pen,64,116,64,123);g.DrawLine(pen,64,128,64,129);}
                }
                if(busy)g.DrawLine(pen,47,190,47+Math.Max(4,percent*6.67f),190);
            }
            PaintKit.Box(g,new RectangleF(28,212,704,169),15,PaintKit.Pane,PaintKit.Line);
            using(var pen=new Pen(PaintKit.Line,1)){
                g.DrawLine(pen,53,296,709,296);
                g.DrawLine(pen,29,440,731,440);
            }
        }

        private void Note(string key)
        {
            carry.Visible=false;
            tip.Visible=true;
            tip.Text=loc[key];
            tip.ForeColor=key=="activated" || key=="saved" || key=="restored" ? PaintKit.Accent : PaintKit.Warning;
        }
        private void Display(string uiState, string currentExe, bool canReturn)
        {
            view=uiState;
            var background=Success ? Clean : Problem;
            heading.BackColor=detail.BackColor=background;
            heading.Text=loc[view];
            detail.Text=loc.Get(view+".help",view=="runtime"?status.Conflicts.Count:status.Tested);
            detail.ForeColor=Success?Color.FromArgb(176,216,216):Color.FromArgb(239,212,183);
            stockInfo.Text=loc["source"]+(status.Version=="-"?"":"    "+status.Version+"   ·   "+status.Machine);
            LocationLabel(stockPath,input);
            destInfo.Text=loc["target"]+"    "+PatchEngine.Edition+"   ·   "+(verified?loc["verified"]:loc["absent"]);
            destPath.Text=@"…\Programs\Moonlight Viewer Plus\Versions\" + Path.GetFileName(PatchEngine.OutputFolder);
            details.SetToolTip(destPath, PatchEngine.OutputFolder);
            previous.Enabled=!busy && canReturn;
            browse.Enabled=verify.Enabled=!busy;
            folder.Enabled=!busy && (verified || Directory.Exists(PatchEngine.OutputFolder));
            report.Enabled=!busy;
            report.Visible=busy || status.Ready || status.State=="missing" || status.State=="viewer";
            change.Enabled=!busy;
            change.Text=busy ? loc["build"] : !status.Ready ? (report.Visible ? loc["location"] : loc["report"]) :
                current ? loc["open"] : verified ? loc["activate"] : loc["build"];
            if (busy && view=="checking") change.Text=loc["check"];
            bool hasProfile=File.Exists(Path.Combine(PatchEngine.OutputFolder,"Moonlight Viewer Plus","MoonlightViewerPlus.ini"));
            carry.Visible=!busy && status.Ready && verified && !current && !hasProfile && SideBySide.Recognized(currentExe);
            tip.Visible=!carry.Visible;
            tip.ForeColor=PaintKit.Dim;
            tip.Text=loc[verified && !current && hasProfile?"copyexists":"separate"];
            if (!busy && status.Ready && verified && !current && SideBySide.Recognized(currentExe) && SideBySide.Running()) {
                bool identical=false;
                try { identical=Bytes.FileDigest(currentExe)==Release.TargetHash; } catch (IOException) { }
                Note(identical ? "same" : "running");
                if (identical) tip.ForeColor=PaintKit.Dim;
            }
            Invalidate();
        }

        private async void Scan(bool create)
        {
            if (busy) return;
            busy=true; percent=0;
            current=verified=false;
            Display(create?"generating":"checking","",false);
            Check next=new Check();
            bool valid=false;
            var progress=new Progress<int>(value=>{
                if(!IsDisposed && busy) { percent=value; Invalidate(Rect(36,185,690,10)); }
            });
            try {
                await Task.Run(()=>{
                    using (var engine=new PatchEngine()) {
                        Action<int> tick=((IProgress<int>)progress).Report;
                        next=create?engine.Generate(input,PatchEngine.OutputFolder,tick):engine.Inspect(input,tick);
                        valid=engine.Verify(PatchEngine.OutputFolder,false);
                        if(next.Ready && !valid && Directory.Exists(PatchEngine.OutputFolder))next.State="occupied";
                    }
                });
            } catch(Exception e) { next.Fail(e); }
            if (IsDisposed || Disposing) return;
            status=next; busy=false; verified=valid;
            UpdateState();
        }
        private void UpdateState()
        {
            string old=pair.Current();
            current=verified && SideBySide.Same(old,pair.Target);
            string state=!status.Ready ? status.State : current ? "active" : verified ? "built" : "ready";
            Display(state,old,pair.Previous().Length>0);
        }
        private void Execute()
        {
            if (busy) return;
            if (!status.Ready) {
                if (report.Visible) PickInput();
                else Export();
                return;
            }
            if (current) {
                if (SideBySide.Running()) { Note("already"); return; }
                try {
                    using(var engine=new PatchEngine())
                        if (!engine.Verify(PatchEngine.OutputFolder,false)) { Note("damaged"); return; }
                    Process.Start(new ProcessStartInfo(pair.Target) { WorkingDirectory=PatchEngine.OutputFolder, UseShellExecute=false });
                } catch { Note("failed.help"); }
            } else if (verified) Switch(false);
            else if (status.Ready) Scan(true);
            else PickInput();
        }
        private void Switch(bool back)
        {
            if (busy) return;
            try {
                Cursor=Cursors.WaitCursor;
                bool keep=carry.Checked;
                Note("switching"); tip.Refresh();
                string result;
                using(var engine=new PatchEngine()) result=pair.Switch(engine,back,keep);
                UpdateState();
                Note(result);
            } catch(Exception e) { status.Fail(e); Note("failed.help"); }
            finally { Cursor=Cursors.Default; }
        }
        private void PickInput()
        {
            using (var dialog=new OpenFileDialog { Title=loc["chooseTitle"], CheckFileExists=true, Multiselect=false,
                    Filter="Moonlight (*.exe)|*.exe",RestoreDirectory=true }) {
                if (File.Exists(input)) dialog.InitialDirectory=Path.GetDirectoryName(input);
                if (dialog.ShowDialog(this)==DialogResult.OK) {
                    input=dialog.FileName;status=new Check();Scan(false);
                }
            }
        }
        private void OpenDirectory()
        {
            try {
                if(Directory.Exists(PatchEngine.OutputFolder))
                    Process.Start(new ProcessStartInfo(PatchEngine.OutputFolder) { UseShellExecute=true });
            } catch { Note("access.help"); }
        }
        private void Export()
        {
            using (var dialog=new SaveFileDialog { Title=loc["exportTitle"],Filter="TXT (*.txt)|*.txt",DefaultExt="txt",
                     FileName="Moonlight-compatibility-"+DateTime.Now.ToString("yyyyMMdd-HHmmss")+".txt",
                     RestoreDirectory=true,OverwritePrompt=true }) {
                if(dialog.ShowDialog(this)!=DialogResult.OK)return;
                try {
                    if (!dialog.FileName.EndsWith(".txt",StringComparison.OrdinalIgnoreCase) ||
                        Bytes.Nested(dialog.FileName,Path.GetDirectoryName(input))) { Note("unsafe.help");return; }
                    File.WriteAllText(dialog.FileName,status.Report(),System.Text.Encoding.UTF8);
                    Note("saved");
                } catch {Note("failed.help");}
            }
        }
    }
}
