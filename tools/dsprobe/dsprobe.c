/* dsprobe: a DirectShow probe for WDM TV and capture drivers in a Windows 98 guest
   (Open Watcom C; build.sh). It does what GraphEdit and AMCap would, without a
   mouse, and writes everything to C:\DSPROBE.LOG (flushed line by line, so a hang
   or crash shows where):
     - the TV tuner, crossbar, TV audio and capture device interfaces, whether
       their filters load (80040154 = the KS proxy's CLSID is not registered: run
       KSCAPTUR.Registration), their pins, mediums, categories and media types;
     - every medium-matched connection between them;
     - the tuner (channel, country, frequency, signal), the crossbars' routes and
       the decoder (standard, lines, lock);
     - then it renders the capture filter and runs the graph.
   Arguments, in any order:
     norun      stop after building the graph
     secs=N     run for N seconds (default 8)
     chan=N     IAMTVTuner::put_Channel(N)
     route=N    route input N of the one-output (video decoder) crossbar
     vport      render the video-port pin; capture: the capture pin (default: preview)
     avi        capture pin -> AVI mux -> C:\DSPROBE.AVI, and a preview; logs the
                frames delivered and dropped
     stay       keep running until its message box is closed
   A message box says when it is done. Read the log and the AVI from the rig's
   disk on the host. */
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <strmif.h>
#include <control.h>
#include <uuids.h>
#include <amvideo.h>
#include <io.h>

static const GUID G_IID_ICreateDevEnum = {0x29840822,0x5B84,0x11D0,{0xBD,0x3B,0x00,0xA0,0xC9,0x11,0xCE,0x86}};
static const GUID G_KSCAT_CAPTURE  = {0x65E8773D,0x8F56,0x11D0,{0xA3,0xB9,0x00,0xA0,0xC9,0x22,0x31,0x96}};
static const GUID G_KSCAT_CROSSBAR = {0xA799A801,0xA46D,0x11D0,{0xA1,0x8C,0x00,0xA0,0x24,0x01,0xDC,0xD4}};
static const GUID G_KSCAT_TVTUNER  = {0xA799A800,0xA46D,0x11D0,{0xA1,0x8C,0x00,0xA0,0x24,0x01,0xDC,0xD4}};
static const GUID G_KSCAT_TVAUDIO  = {0xA799A802,0xA46D,0x11D0,{0xA1,0x8C,0x00,0xA0,0x24,0x01,0xDC,0xD4}};
static const GUID G_IID_IKsPin     = {0xb61178d1,0xa2d9,0x11cf,{0x9e,0x53,0x00,0xaa,0x00,0xa2,0x16,0xa1}};
static const GUID G_MEDIUM_STD     = {0x4747B320,0x62CE,0x11CF,{0xA5,0xD6,0x28,0xDB,0x04,0xC1,0x00,0x00}};
static const GUID G_PROPSET_PIN    = {0x9b00f101,0x1567,0x11d1,{0xb3,0xf1,0x00,0xaa,0x00,0x37,0x61,0xc5}};
static const GUID G_PINCAT_CAPTURE = {0xfb6c4281,0x0353,0x11d1,{0x90,0x5f,0x00,0x00,0xc0,0xcc,0x16,0xba}};
static const GUID G_PINCAT_PREVIEW = {0xfb6c4282,0x0353,0x11d1,{0x90,0x5f,0x00,0x00,0xc0,0xcc,0x16,0xba}};
static const GUID G_PINCAT_VPORT   = {0xfb6c4285,0x0353,0x11d1,{0x90,0x5f,0x00,0x00,0xc0,0xcc,0x16,0xba}};

typedef struct { ULONG Size, Count; } KSMI;
typedef struct { GUID Set; ULONG Id, Flags; } KSMED;
typedef struct IKsPinVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *KsQueryMediums)(void *, KSMI **);
} IKsPinVtbl;
typedef struct { IKsPinVtbl *lpVtbl; } IKsPinX;

static FILE *lg;
static void L(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    vfprintf(lg, fmt, ap); va_end(ap);
    fputc('\n', lg); fflush(lg); _commit(_fileno(lg));
}
static char *gs(const GUID *g)
{
    static char b[4][48]; static int n; char *p = b[n++ & 3];
    sprintf(p, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1],
            g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
    return p;
}
static char *ws(const WCHAR *w)
{
    static char b[4][300]; static int n; char *p = b[n++ & 3];
    WideCharToMultiByte(CP_ACP, 0, w ? w : L"(null)", -1, p, 300, NULL, NULL);
    return p;
}

#define MAXF 12
#define MAXP 16
typedef struct {
    IPin *pin; int dir; char name[64]; KSMED med[4]; int nmed; GUID cat; int hascat; int used;
} PINF;
typedef struct { IBaseFilter *f; char name[128]; const char *cat; PINF p[MAXP]; int np; } FLT;
static FLT F[MAXF]; static int NF;
static IGraphBuilder *G;

static void dump_pins(FLT *f)
{
    IEnumPins *ep; IPin *pin; ULONG got; HRESULT hr;
    hr = IBaseFilter_EnumPins(f->f, &ep);
    if (FAILED(hr)) { L("  EnumPins hr=%08lX", hr); return; }
    while (IEnumPins_Next(ep, 1, &pin, &got) == S_OK && f->np < MAXP) {
        PINF *p = &f->p[f->np++]; PIN_INFO pi; IKsPinX *kp; IKsPropertySet *ps; IEnumMediaTypes *em; AM_MEDIA_TYPE *mt; int n = 0;
        memset(p, 0, sizeof(*p)); p->pin = pin;
        IPin_QueryPinInfo(pin, &pi); if (pi.pFilter) IBaseFilter_Release(pi.pFilter);
        p->dir = pi.dir; strcpy(p->name, ws(pi.achName));
        if (SUCCEEDED(IPin_QueryInterface(pin, &IID_IKsPropertySet, (void **) &ps))) {
            DWORD ret;
            if (SUCCEEDED(IKsPropertySet_Get(ps, &G_PROPSET_PIN, 0, NULL, 0, &p->cat, sizeof(GUID), &ret))) p->hascat = 1;
            IKsPropertySet_Release(ps);
        }
        L("  pin %d %s '%s' cat=%s", f->np - 1, p->dir == PINDIR_INPUT ? "IN " : "OUT", p->name, p->hascat ? gs(&p->cat) : "-");
        hr = IPin_QueryInterface(pin, &G_IID_IKsPin, (void **) &kp);
        if (SUCCEEDED(hr)) {
            KSMI *mi = NULL;
            hr = kp->lpVtbl->KsQueryMediums(kp, &mi);
            if (SUCCEEDED(hr) && mi) {
                KSMED *m = (KSMED *) (mi + 1); ULONG i;
                for (i = 0; i < mi->Count; i++) {
                    L("     medium %s id=%lu flags=%lu", gs(&m[i].Set), m[i].Id, m[i].Flags);
                    if (p->nmed < 4) p->med[p->nmed++] = m[i];
                }
                CoTaskMemFree(mi);
            } else L("     KsQueryMediums hr=%08lX", hr);
            kp->lpVtbl->Release(kp);
        } else L("     no IKsPin hr=%08lX", hr);
        if (SUCCEEDED(IPin_EnumMediaTypes(pin, &em))) {
            while (IEnumMediaTypes_Next(em, 1, &mt, &got) == S_OK) {
                if (n++ < 6) {
                    if (IsEqualGUID(&mt->formattype, &FORMAT_VideoInfo) && mt->pbFormat) {
                        VIDEOINFOHEADER *vi = (VIDEOINFOHEADER *) mt->pbFormat;
                        L("     mt major=%s sub=%s VIH %ldx%ld bpp=%d comp=%08lX", gs(&mt->majortype), gs(&mt->subtype), vi->bmiHeader.biWidth,
                          vi->bmiHeader.biHeight, vi->bmiHeader.biBitCount, vi->bmiHeader.biCompression);
                    } else
                        L("     mt major=%s sub=%s fmt=%s", gs(&mt->majortype), gs(&mt->subtype), gs(&mt->formattype));
                }
                if (mt->pbFormat) CoTaskMemFree(mt->pbFormat);
                if (mt->pUnk) IUnknown_Release(mt->pUnk);
                CoTaskMemFree(mt);
            }
            if (n > 6) L("     (%d media types)", n);
            IEnumMediaTypes_Release(em);
        }
    }
    IEnumPins_Release(ep);
}

static void load_cat(ICreateDevEnum *de, const GUID *cat, const char *cname)
{
    IEnumMoniker *em = NULL; IMoniker *mk; ULONG got; HRESULT hr;
    hr = ICreateDevEnum_CreateClassEnumerator(de, cat, &em, 0);
    L("category %s %s: hr=%08lX", cname, gs(cat), hr);
    if (hr != S_OK || !em) return;
    while (IEnumMoniker_Next(em, 1, &mk, &got) == S_OK && NF < MAXF) {
        IPropertyBag *pb; VARIANT v; FLT *f = &F[NF]; WCHAR wn[128];
        memset(f, 0, sizeof(*f)); f->cat = cname; strcpy(f->name, "?");
        if (SUCCEEDED(IMoniker_BindToStorage(mk, NULL, NULL, &IID_IPropertyBag, (void **) &pb))) {
            VariantInit(&v);
            if (SUCCEEDED(IPropertyBag_Read(pb, L"FriendlyName", &v, NULL))) { strcpy(f->name, ws((*(BSTR *) ((char *) &v + 8)))); VariantClear(&v); }
            VariantInit(&v);
            if (SUCCEEDED(IPropertyBag_Read(pb, L"DevicePath", &v, NULL))) { L(" device '%s' path %s", f->name, ws((*(BSTR *) ((char *) &v + 8)))); VariantClear(&v); }
            else L(" device '%s' (no DevicePath)", f->name);
            IPropertyBag_Release(pb);
        }
        hr = IMoniker_BindToObject(mk, NULL, NULL, &IID_IBaseFilter, (void **) &f->f);
        L("  BindToObject hr=%08lX", hr);
        if (SUCCEEDED(hr)) {
            MultiByteToWideChar(CP_ACP, 0, f->name, -1, wn, 128);
            hr = IGraphBuilder_AddFilter(G, f->f, wn);
            L("  AddFilter hr=%08lX", hr);
            dump_pins(f); NF++;
        }
        IMoniker_Release(mk);
    }
    IEnumMoniker_Release(em);
}

static int med_match(PINF *a, PINF *b)
{
    int i, j;
    for (i = 0; i < a->nmed; i++)
        for (j = 0; j < b->nmed; j++)
            if (!IsEqualGUID(&a->med[i].Set, &G_MEDIUM_STD) && !IsEqualGUID(&a->med[i].Set, &GUID_NULL)
                && IsEqualGUID(&a->med[i].Set, &b->med[j].Set) && a->med[i].Id == b->med[j].Id)
                return 1;
    return 0;
}

static void render(ICaptureGraphBuilder2 *cb, IBaseFilter *cap, const GUID *cat, const char *nm)
{
    HRESULT hr = ICaptureGraphBuilder2_RenderStream(cb, cat, &MEDIATYPE_Video, (IUnknown *) cap, NULL, NULL);
    L("RenderStream %s video: hr=%08lX", nm, hr);
}

static void dump_graph(void)
{
    IEnumFilters *ef; IBaseFilter *bf; ULONG got;
    if (FAILED(IGraphBuilder_EnumFilters(G, &ef))) return;
    L("graph:");
    while (IEnumFilters_Next(ef, 1, &bf, &got) == S_OK) {
        FILTER_INFO fi; IEnumPins *ep; IPin *pin, *to;
        IBaseFilter_QueryFilterInfo(bf, &fi); if (fi.pGraph) IFilterGraph_Release(fi.pGraph);
        L(" filter '%s'", ws(fi.achName));
        if (SUCCEEDED(IBaseFilter_EnumPins(bf, &ep))) {
            while (IEnumPins_Next(ep, 1, &pin, &got) == S_OK) {
                PIN_INFO pi, pj; IPin_QueryPinInfo(pin, &pi); if (pi.pFilter) IBaseFilter_Release(pi.pFilter);
                if (IPin_ConnectedTo(pin, &to) == S_OK) {
                    FILTER_INFO fj; AM_MEDIA_TYPE mt;
                    IPin_QueryPinInfo(to, &pj); IBaseFilter_QueryFilterInfo(pj.pFilter, &fj); if (fj.pGraph) IFilterGraph_Release(fj.pGraph);
                    IBaseFilter_Release(pj.pFilter);
                    if (pi.dir == PINDIR_OUTPUT) {
                        IPin_ConnectionMediaType(pin, &mt);
                        L("   '%s' -> '%s'.'%s'  sub=%s", ws(pi.achName), ws(fj.achName), ws(pj.achName), gs(&mt.subtype));
                    }
                    IPin_Release(to);
                } else
                    L("   '%s' (%s) unconnected", ws(pi.achName), pi.dir == PINDIR_INPUT ? "in" : "out");
                IPin_Release(pin);
            }
            IEnumPins_Release(ep);
        }
        IBaseFilter_Release(bf);
    }
    IEnumFilters_Release(ef);
}

int PASCAL WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show)
{
    ICreateDevEnum *de; ICaptureGraphBuilder2 *cb; IMediaControl *mc; HRESULT hr; int i, j, a, b;
    int norun = strstr(cmd, "norun") != NULL, chan = 0, secs = 8, route = -1; char *q;
    FLT *cap = NULL;
    if ((q = strstr(cmd, "chan=")) != NULL) chan = atoi(q + 5);
    if ((q = strstr(cmd, "secs=")) != NULL) secs = atoi(q + 5);
    if ((q = strstr(cmd, "route=")) != NULL) route = atoi(q + 6);
    lg = fopen("C:\\DSPROBE.LOG", "w");
    if (!lg) return 1;
    L("dsprobe start: %s", cmd);
    hr = CoInitialize(NULL); L("CoInitialize %08lX", hr);
    hr = CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **) &G);
    L("FilterGraph %08lX", hr); if (FAILED(hr)) return 1;
    hr = CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &G_IID_ICreateDevEnum, (void **) &de);
    L("SystemDeviceEnum %08lX", hr); if (FAILED(hr)) return 1;
    load_cat(de, &G_KSCAT_TVTUNER, "tvtuner");
    load_cat(de, &G_KSCAT_CROSSBAR, "crossbar");
    load_cat(de, &G_KSCAT_TVAUDIO, "tvaudio");
    load_cat(de, &G_KSCAT_CAPTURE, "capture");
    /* connect every medium-matched out -> in pair between different filters */
    for (a = 0; a < NF; a++) for (i = 0; i < F[a].np; i++) {
        PINF *o = &F[a].p[i];
        if (o->dir != PINDIR_OUTPUT) continue;
        for (b = 0; b < NF; b++) for (j = 0; j < F[b].np; j++) {
            PINF *n = &F[b].p[j];
            if (a == b || n->dir != PINDIR_INPUT || o->used || n->used || !med_match(o, n)) continue;
            hr = IGraphBuilder_ConnectDirect(G, o->pin, n->pin, NULL);
            L("connect '%s'.'%s' -> '%s'.'%s': hr=%08lX", F[a].name, o->name, F[b].name, n->name, hr);
            if (SUCCEEDED(hr)) o->used = n->used = 1;
        }
    }
    for (a = 0; a < NF; a++) if (!strcmp(F[a].cat, "capture")) {
        for (i = 0; i < F[a].np; i++) if (F[a].p[i].hascat && (IsEqualGUID(&F[a].p[i].cat, &G_PINCAT_CAPTURE) || IsEqualGUID(&F[a].p[i].cat, &G_PINCAT_VPORT)))
            cap = &F[a];
    }
    for (a = 0; a < NF; a++) {
        IAMCrossbar *xb; IAMTVTuner *tv; IAMAnalogVideoDecoder *vd;
        if (SUCCEEDED(IBaseFilter_QueryInterface(F[a].f, &IID_IAMCrossbar, (void **) &xb))) {
            long no = 0, ni = 0, r, t, k;
            hr = IAMCrossbar_get_PinCounts(xb, &no, &ni); L("crossbar '%s' PinCounts hr=%08lX out=%ld in=%ld", F[a].name, hr, no, ni);
            for (k = 0; k < ni; k++) { hr = IAMCrossbar_get_CrossbarPinInfo(xb, TRUE, k, &r, &t); L("  in %ld: hr=%08lX related=%ld type=%ld", k, hr, r, t); }
            for (k = 0; k < no; k++) { long rt = -1; hr = IAMCrossbar_get_CrossbarPinInfo(xb, FALSE, k, &r, &t); IAMCrossbar_get_IsRoutedTo(xb, k, &rt); L("  out %ld: hr=%08lX related=%ld type=%ld routed-from=%ld", k, hr, r, t, rt); }
            if (route >= 0 && no == 1 && route < ni) { hr = IAMCrossbar_Route(xb, 0, route); L("  Route out 0 <- in %d: hr=%08lX", route, hr); }
            IAMCrossbar_Release(xb);
        }
        if (SUCCEEDED(IBaseFilter_QueryInterface(F[a].f, &IID_IAMTVTuner, (void **) &tv))) {
            long c = 0, vs = 0, as = 0, mn = 0, mx = 0, cc = 0, sg = -9, fr = 0, std = 0; TunerInputType it = 0;
            hr = IAMTVTuner_get_Channel(tv, &c, &vs, &as); L("tuner get_Channel hr=%08lX ch=%ld", hr, c);
            hr = IAMTVTuner_ChannelMinMax(tv, &mn, &mx); L("tuner ChannelMinMax hr=%08lX %ld..%ld", hr, mn, mx);
            hr = IAMTVTuner_get_CountryCode(tv, &cc); L("tuner country hr=%08lX %ld", hr, cc);
            hr = IAMTVTuner_get_InputType(tv, 0, &it); L("tuner inputtype hr=%08lX %d (0=cable 1=antenna)", hr, (int) it);
            hr = IAMTVTuner_get_AvailableTVFormats(tv, &std); L("tuner formats hr=%08lX %08lX", hr, std);
            if (chan) { hr = IAMTVTuner_put_Channel(tv, chan, -1, -1); L("tuner put_Channel %d hr=%08lX", chan, hr); }
            hr = IAMTVTuner_get_VideoFrequency(tv, &fr); L("tuner video freq hr=%08lX %ld Hz", hr, fr);
            hr = IAMTVTuner_SignalPresent(tv, &sg); L("tuner SignalPresent hr=%08lX %ld", hr, sg);
            IAMTVTuner_Release(tv);
        }
        if (SUCCEEDED(IBaseFilter_QueryInterface(F[a].f, &IID_IAMAnalogVideoDecoder, (void **) &vd))) {
            long st = 0, av = 0, lines = 0, lock = -9;
            hr = IAMAnalogVideoDecoder_get_AvailableTVFormats(vd, &av); L("decoder '%s' formats hr=%08lX %08lX", F[a].name, hr, av);
            hr = IAMAnalogVideoDecoder_get_TVFormat(vd, &st); L("decoder TVFormat hr=%08lX %08lX", hr, st);
            hr = IAMAnalogVideoDecoder_get_NumberOfLines(vd, &lines); L("decoder lines hr=%08lX %ld", hr, lines);
            hr = IAMAnalogVideoDecoder_get_HorizontalLocked(vd, &lock); L("decoder HLocked hr=%08lX %ld", hr, lock);
            IAMAnalogVideoDecoder_Release(vd);
        }
    }
    if (!cap) { L("no capture filter with capture/videoport pins"); goto done; }
    L("capture filter: '%s'", cap->name);
    hr = CoCreateInstance(&CLSID_CaptureGraphBuilder2, NULL, CLSCTX_INPROC_SERVER, &IID_ICaptureGraphBuilder2, (void **) &cb);
    L("CaptureGraphBuilder2 %08lX", hr);
    if (SUCCEEDED(hr)) {
        ICaptureGraphBuilder2_SetFiltergraph(cb, G);
        if (strstr(cmd, "avi")) {
            IBaseFilter *mux = NULL; IFileSinkFilter *sink = NULL;
            hr = ICaptureGraphBuilder2_SetOutputFileName(cb, &MEDIASUBTYPE_Avi, L"C:/DSPROBE.AVI", &mux, &sink);
            L("SetOutputFileName hr=%08lX", hr);
            if (SUCCEEDED(hr)) {
                hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_CAPTURE, &MEDIATYPE_Video, (IUnknown *) cap->f, NULL, mux);
                L("RenderStream CAPTURE -> AVI mux: hr=%08lX", hr);
            }
            render(cb, cap->f, &G_PINCAT_PREVIEW, "PREVIEW");
        } else if (strstr(cmd, "vport")) render(cb, cap->f, &G_PINCAT_VPORT, "VIDEOPORT");
        else if (strstr(cmd, "capture")) render(cb, cap->f, &G_PINCAT_CAPTURE, "CAPTURE");
        else render(cb, cap->f, &G_PINCAT_PREVIEW, "PREVIEW");
    }
    dump_graph();
    if (!norun && SUCCEEDED(IGraphBuilder_QueryInterface(G, &IID_IMediaControl, (void **) &mc))) {
        OAFilterState st = -1; DWORD t0; MSG msg;
        hr = IMediaControl_Run(mc); L("Run hr=%08lX", hr);
        t0 = GetTickCount();
        while (GetTickCount() - t0 < (DWORD) secs * 1000) {
            while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); }
            Sleep(20);
        }
        for (i = 0; i < cap->np; i++) {
            IAMDroppedFrames *df;
            if (SUCCEEDED(IPin_QueryInterface(cap->p[i].pin, &IID_IAMDroppedFrames, (void **) &df))) {
                long nd = -1, nn = -1, sz = -1;
                IAMDroppedFrames_GetNumDropped(df, &nd); IAMDroppedFrames_GetNumNotDropped(df, &nn); IAMDroppedFrames_GetAverageFrameSize(df, &sz);
                L("pin %d frames: delivered=%ld dropped=%ld avg size=%ld", i, nn, nd, sz);
                IAMDroppedFrames_Release(df);
            }
        }
        hr = IMediaControl_GetState(mc, 1000, &st); L("GetState hr=%08lX state=%ld", hr, (long) st);
        if (!strstr(cmd, "stay")) { hr = IMediaControl_Stop(mc); L("Stop hr=%08lX", hr); }
        else { L("staying"); MessageBox(NULL, "dsprobe running; OK to stop", "dsprobe", MB_OK); IMediaControl_Stop(mc); }
    }
done:
    L("dsprobe done");
    fclose(lg);
    MessageBox(NULL, "dsprobe done", "dsprobe", MB_OK);
    return 0;
}
