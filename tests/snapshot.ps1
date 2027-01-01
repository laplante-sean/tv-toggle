# Saves a picture of one of the app's own windows, without needing it to be in front.
#   snapshot.ps1 <window class> <output.png>
param([string]$Class, [string]$Out)
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Runtime.InteropServices;
public static class Snap {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string c, string t);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  struct RECT { public int L, T, R, B; }
  public static string Take(string cls, string file) {
    SetThreadDpiAwarenessContext(new IntPtr(-4));
    var h = FindWindow(cls, null); if (h == IntPtr.Zero) return "window not found";
    RECT r; GetWindowRect(h, out r);
    using (var b = new Bitmap(r.R - r.L, r.B - r.T)) {
      using (var g = Graphics.FromImage(b)) { var dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); }
      b.Save(file); return b.Width + "x" + b.Height;
    }
  }
}
'@
[Snap]::Take($Class, $Out)
