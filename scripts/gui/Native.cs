using System;
using System.Text;
using System.Runtime.InteropServices;
using System.Collections.Generic;
public static class ChaosGui {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc callback, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
    [DllImport("user32.dll",EntryPoint="GetWindowLongW")] private static extern int GetWindowLong(IntPtr hwnd,int index);
    public static bool IsMirrored(IntPtr hwnd) { return (GetWindowLong(hwnd,-20) & 0x00400000) != 0; }
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hwnd, StringBuilder name, int size);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr hwnd, StringBuilder name, int size);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out Rect rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr hwnd,int command);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr hwnd,uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int X,Y; public Point(int x,int y){X=x;Y=y;} }
    [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr hwnd,IntPtr rect,IntPtr region,uint flags);
    public static bool IsUnobscured(IntPtr hwnd,Rect rect){
        foreach(int x in new[]{rect.Left+12,(rect.Left+rect.Right)/2,rect.Right-12})
            foreach(int y in new[]{rect.Top+12,(rect.Top+rect.Bottom)/2,rect.Bottom-12}){
                IntPtr hit=WindowFromPoint(new Point(x,y));
                if(hit!=hwnd && GetAncestor(hit,2)!=hwnd)return false;
            }
        return true;
    }
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll", SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr hwnd,uint msg,IntPtr wp,IntPtr lp,uint flags,uint timeout,out IntPtr result);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr menu,int position);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll")] public static extern uint GetMenuItemID(IntPtr menu,int position);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetMenuString(IntPtr menu,uint position,StringBuilder text,int max,uint flags);
    [DllImport("dwmapi.dll")] public static extern int DwmFlush();
    public static string Title(IntPtr hwnd) { var s=new StringBuilder(512);GetWindowText(hwnd,s,s.Capacity);return s.ToString(); }
    public static IntPtr Find(uint process, string cls, string title) {
        IntPtr result=IntPtr.Zero;
        EnumWindows((h,l)=>{
            uint pid;GetWindowThreadProcessId(h,out pid);
            if(pid!=process || !IsWindowVisible(h))return true;
            var name=new StringBuilder(256);GetClassName(h,name,name.Capacity);
            if(name.ToString()==cls && (String.IsNullOrEmpty(title) || Title(h)==title)){result=h;return false;}
            return true;
        },IntPtr.Zero);
        return result;
    }
    public static string Describe(uint process) {
        var output=new StringBuilder();
        EnumWindows((h,l)=>{
            uint pid;GetWindowThreadProcessId(h,out pid);
            if(pid!=process)return true;
            var name=new StringBuilder(256);GetClassName(h,name,name.Capacity);
            Rect rect;GetWindowRect(h,out rect);
            output.AppendLine(String.Format("hwnd=0x{0:X} visible={1} enabled={2} class={3} title={4} bounds={5},{6},{7},{8}",
                h.ToInt64(),IsWindowVisible(h),IsWindowEnabled(h),name,Title(h),rect.Left,rect.Top,rect.Right,rect.Bottom));
            return true;
        },IntPtr.Zero);
        return output.Length==0?"No top-level windows on the capture thread's desktop.":output.ToString();
    }
    public static uint MenuCommand(IntPtr menu,string label) {
        for(int i=0;i<GetMenuItemCount(menu);i++){
            IntPtr sub=GetSubMenu(menu,i);
            if(sub!=IntPtr.Zero){uint found=MenuCommand(sub,label);if(found!=0)return found;continue;}
            var text=new StringBuilder(512);GetMenuString(menu,(uint)i,text,text.Capacity,0x400);
            if(text.ToString().Split('\t')[0].Replace("&","")==label)return GetMenuItemID(menu,i);
        }
        return 0;
    }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string className,string title);
    public static long TabCount(IntPtr tabs) {
        IntPtr count;
        if(SendMessageTimeout(tabs,0x1304,IntPtr.Zero,IntPtr.Zero,2,1000,out count)==IntPtr.Zero)return -1;
        return count.ToInt64();
    }
    public static long TabSelected(IntPtr tabs) {
        IntPtr index;
        if(SendMessageTimeout(tabs,0x130B,IntPtr.Zero,IntPtr.Zero,2,1000,out index)==IntPtr.Zero)return -1;
        return index.ToInt64();
    }
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hwnd,ref Point point);
    public static int ColumnWidth(IntPtr list,int column) {
        IntPtr width;
        if(SendMessageTimeout(list,0x101D,(IntPtr)column,IntPtr.Zero,2,1000,out width)==IntPtr.Zero)return 0;
        return width.ToInt32();
    }
    public static int FirstRowY(IntPtr list) {
        IntPtr header;
        if(SendMessageTimeout(list,0x101F,IntPtr.Zero,IntPtr.Zero,2,1000,out header)==IntPtr.Zero)return -1;
        Rect rect; var origin=new Point(0,0);
        if(!GetWindowRect(header,out rect)||!ClientToScreen(list,ref origin))return -1;
        return rect.Bottom-origin.Y;
    }
    public static bool ClickCell(IntPtr list,int x,int y) {
        // A ListView can run a modal mouse-tracking loop on button-down.
        // Queue both messages before waiting, rather than synchronously waiting
        // for down to return before sending up.
        IntPtr point=(IntPtr)((y<<16)|(x&0xffff));
        return PostMessage(list,0x0201,(IntPtr)1,point) &&
               PostMessage(list,0x0202,IntPtr.Zero,point);
    }
    public static bool HasFileImages(IntPtr list) {
        IntPtr images;
        return SendMessageTimeout(list,0x1002,(IntPtr)1,IntPtr.Zero,2,1000,out images)!=IntPtr.Zero && images!=IntPtr.Zero;
    }
    public static bool HasAppIcon(IntPtr hwnd) {
        IntPtr icon;
        if(SendMessageTimeout(hwnd,0x007F,IntPtr.Zero,IntPtr.Zero,2,1000,out icon)!=IntPtr.Zero && icon!=IntPtr.Zero)return true;
        // Class icons are used when WM_GETICON has no explicit per-window icon.
        return GetClassLongPtr(hwnd,-14)!=IntPtr.Zero;
    }
    [DllImport("user32.dll",EntryPoint="GetClassLongPtrW")] private static extern IntPtr GetClassLongPtr(IntPtr hwnd,int index);
    public static long ListCount(IntPtr list) {
        IntPtr count;
        if(SendMessageTimeout(list,0x1004,IntPtr.Zero,IntPtr.Zero,2,1000,out count)==IntPtr.Zero)return -1;
        return count.ToInt64();
    }
}
