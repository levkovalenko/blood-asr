// Small Windows GDI+ adapter. All drawing runs on the UI thread, in device pixels.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

using namespace Gdiplus;
static ULONG_PTR token;
static bool tried;
static bool available() {
    if (!tried) {
        GdiplusStartupInput input;
        if (GdiplusStartup(&token,&input,nullptr)!=Ok) token=0;
        tried=true;
    }
    return token!=0;
}
extern "C" void paint_shutdown() {
    if (token) GdiplusShutdown(token);
    token=0;
}
static Color ink(COLORREF c) { return Color(255,GetRValue(c),GetGValue(c),GetBValue(c)); }
struct Surface {
    HDC dc;
    int saved;
    RectF rect;
    Surface(HDC h,RECT r) : dc(h), saved(SaveDC(h)) {
        POINT p[]={{r.left,r.top},{r.right,r.bottom}};
        LPtoDP(h,p,2);
        SetMapMode(h,MM_TEXT);
        SetWindowOrgEx(h,0,0,nullptr);
        SetViewportOrgEx(h,0,0,nullptr);
        rect=RectF((REAL)p[0].x,(REAL)p[0].y,(REAL)(p[1].x-p[0].x),(REAL)(p[1].y-p[0].y));
    }
    ~Surface() { RestoreDC(dc,saved); }
};
extern "C" BOOL smooth_text(HDC dc,HFONT font,const WCHAR *text,RECT r,COLORREF color,UINT flags) {
    if (!*text) return TRUE;
    LOGFONTW spec={};
    if (!GetObjectW(font,sizeof spec,&spec) || !available()) return FALSE;
    POINT pos[]={{0,0},{0,-spec.lfHeight}};
    LPtoDP(dc,pos,2);
    int em=pos[1].y-pos[0].y;
    if (em<6 || em>300) return FALSE;
    Surface canvas(dc,r);
    if (canvas.rect.Width<=0 || canvas.rect.Height<=0) return TRUE;
    Graphics g(dc);
    g.SetPageUnit(UnitPixel);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    const WCHAR *face=spec.lfWeight>=600?L"Segoe UI Semibold":spec.lfFaceName;
    Font f(face,(REAL)em,FontStyleRegular,UnitPixel);
    if (f.GetLastStatus()!=Ok) return FALSE;
    StringFormat fmt(StringFormat::GenericTypographic());
    INT options=StringFormatFlagsLineLimit;
    if (flags&DT_SINGLELINE) options|=StringFormatFlagsNoWrap;
    fmt.SetFormatFlags(options);
    if (flags&DT_CENTER) fmt.SetAlignment(StringAlignmentCenter);
    if (flags&DT_RIGHT) fmt.SetAlignment(StringAlignmentFar);
    if (flags&DT_VCENTER) fmt.SetLineAlignment(StringAlignmentCenter);
    if (flags&DT_END_ELLIPSIS) fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush brush(ink(color));
    if (flags&0x80000000u) {
        // A live draft follows the last spoken word. Measure in the same font,
        // resolution and line layout used for the paint, including at 150% DPI.
        fmt.SetTrimming(StringTrimmingNone);
        INT end=lstrlenW(text),lo=0,hi=end;
        while (lo<hi) {
            INT mid=(hi+lo)/2,fit=0,lines=0;
            RectF measured;
            if (g.MeasureString(text+mid,end-mid,&f,canvas.rect,&fmt,&measured,&fit,&lines)!=Ok) return FALSE;
            if (fit==end-mid) hi=mid; else lo=mid+1;
        }
        if (lo>0 && lo<end) {
            int boundary=lo;
            while (boundary<end && boundary-lo<16 && text[boundary-1]!=L' ') boundary++;
            if (boundary<end && boundary-lo<16) lo=boundary;
            if (IS_LOW_SURROGATE(text[lo])) lo++;
            text+=lo;
        }
    }
    return g.DrawString(text,-1,&f,canvas.rect,&fmt,&brush)==Ok;
}
extern "C" BOOL smooth_box(HDC dc,RECT r,COLORREF color,int radius) {
    if (!available() || r.right<=r.left || r.bottom<=r.top) return FALSE;
    Surface canvas(dc,r);
    Graphics g(dc);
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    RectF a=canvas.rect;
    REAL d=2*radius*a.Width/(r.right-r.left);
    if (d>a.Width) d=a.Width;
    if (d>a.Height) d=a.Height;
    if (d<=0) return FALSE;
    GraphicsPath path;
    path.AddArc(a.X,a.Y,d,d,180.f,90.f);
    path.AddArc(a.GetRight()-d,a.Y,d,d,270.f,90.f);
    path.AddArc(a.GetRight()-d,a.GetBottom()-d,d,d,0.f,90.f);
    path.AddArc(a.X,a.GetBottom()-d,d,d,90.f,90.f);
    path.CloseFigure();
    SolidBrush fill(ink(color));
    return g.FillPath(&fill,&path)==Ok;
}
