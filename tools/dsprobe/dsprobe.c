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
     cc         also RenderStream(PIN_CATEGORY_CC), or of the VBI pin when the filter
                has no CC pin: tee -> WDM CC decoder -> Line 21 decoder, shown on the
                preview; logs the Line 21 decoder's service and, after the run, the
                CC decoder's codec filtering properties (lines requested/found,
                statistics: bytes output, line confidence)
     ttx        also the VBI pin -> WST Codec (loaded from KSCATEGORY_VBICODEC: the
                builder does not find it) -> WST Decoder -> a renderer (moved to
                0,0 in front); logs the WST Codec's pin statistics after the run
     notee      with ttx: no TELETEXT render first, and the builder's Tee taken
                off the VBI pin, which goes straight to the WST Codec
     viagrab    with ttx (and notee): the VBI pin -> Sample Grabber -> WST Codec,
                a user-mode hop (the kernel VBI pin -> WST Codec never starts
                ATI's PAL VBI stream)
     vbidump    the VBI pin -> Sample Grabber -> Null Renderer; one buffer saved
                to C:\VBI.BIN after the run (lines as the codecs get them). With
                pal, after ttx: the grabber goes on a free output of the graph's
                Tee/Sink-to-Sink Converter, since connecting the grabber's output
                makes it reconnect its input, which loses the 625-line type
     pal        put the decoder in PAL-B and, as ATI MMC's TV does, set the VBI
                pin's format to its 625-line caps (IAMStreamConfig::SetFormat)
                before anything connects it: then the driver captures PAL VBI
     teegrab    with pal vbidump: the VBI pin -> the KS Tee (MSTEE, KSCATEGORY_SPLITTER)
                by hand -> Sample Grabber, a kernel-to-kernel hop with no codec
     ntscfmt    SetFormat the VBI pin's 525-line caps first (as pal does the 625-line)
     (always)   the VBI pin's and its peer's KSPROPSETID_Connection state, framing,
                through IOCTL_KS_PROPERTY on their kernel handles, before and 1.5 s
                after Run
     wstfmt     with vbidump: then do to the VBI pin what Philips' Teletext 1.3
                (WSTDEC + Nogatech's VbiCallback.dll) does: line start times
                10000/11000/10000, disconnect, SetFormat, reconnect; logs each hr
     vbiseq     with vbidump: log each VBI sample's field flags (AM_SAMPLE2_PROPERTIES
                dwTypeSpecificFlags) and write the first 120 to C:\VBIS.BIN
                ([length][flags][bytes] each)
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
static const GUID G_PINCAT_VBI     = {0xfb6c4284,0x0353,0x11d1,{0x90,0x5f,0x00,0x00,0xc0,0xcc,0x16,0xba}};
static const GUID G_PINCAT_TTX     = {0xfb6c4288,0x0353,0x11d1,{0x90,0x5f,0x00,0x00,0xc0,0xcc,0x16,0xba}};
static const GUID G_PINCAT_CC      = {0xfb6c4289,0x0353,0x11d1,{0x90,0x5f,0x00,0x00,0xc0,0xcc,0x16,0xba}};
static const GUID G_FMT_VBI        = {0xf72a76e0,0xeb0a,0x11d0,{0xac,0xe4,0x00,0x00,0xc0,0xcc,0x16,0xba}};
static const GUID G_CLSID_WSTDEC   = {0x70bc06e0,0x5666,0x11d3,{0xa1,0x84,0x00,0x10,0x5a,0xef,0x9f,0x33}};
static const GUID G_KSCAT_SPLITTER = {0x0a4252a0,0x7e70,0x11d0,{0xa5,0xd6,0x28,0xdb,0x04,0xc1,0x00,0x00}};
static const GUID G_KSCAT_VBICODEC = {0x07dad660,0x22f1,0x11d1,{0xa9,0xf4,0x00,0xc0,0x4f,0xbb,0xde,0x8f}};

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
                    } else if (IsEqualGUID(&mt->formattype, &G_FMT_VBI) && mt->pbFormat && (mt->cbFormat >= 44)) {
                        ULONG *v = (ULONG *) mt->pbFormat; /* KS_VBIINFOHEADER */
                        L("     mt VBI sub=%s lines %lu-%lu rate %lu Hz start %lu (min %lu max %lu) end %lu std %08lX samples %lu stride %lu size %lu",
                          gs(&mt->subtype), v[0], v[1], v[2], v[5], v[3], v[4], v[6], v[7], v[8], v[9], v[10]);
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

/* IAMLine21Decoder (il21dec.h), declared here: Open Watcom's headers lack it */
typedef struct L21 L21;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(L21 *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(L21 *);
    ULONG (STDMETHODCALLTYPE *Release)(L21 *);
    HRESULT (STDMETHODCALLTYPE *GetDecoderLevel)(L21 *, int *);
    HRESULT (STDMETHODCALLTYPE *GetCurrentService)(L21 *, int *);
    HRESULT (STDMETHODCALLTYPE *SetCurrentService)(L21 *, int);
    HRESULT (STDMETHODCALLTYPE *GetServiceState)(L21 *, int *);
    HRESULT (STDMETHODCALLTYPE *SetServiceState)(L21 *, int);
} L21VT;
struct L21 { L21VT *lpVtbl; };
static const GUID G_IID_L21 = {0x6e8d4a21,0x310c,0x11d0,{0xb7,0x9a,0x00,0xaa,0x00,0x37,0x67,0xa7}};

/* turn the Line 21 Decoder's caption service on (CC1), logging what it was */
static IBaseFilter *g_wst;

/* IAMWstDecoder (iwstdec.h), called through its vtable: 3 GetDecoderLevel,
   4 GetCurrentService, 5 GetServiceState, 6 SetServiceState (AM_WST_STATE_On 1) */
static const GUID G_IID_WSTDEC = {0xc056de21,0x75c2,0x11d3,{0xa1,0x84,0x00,0x10,0x5a,0xef,0x9f,0x33}};
typedef HRESULT (__stdcall *WSTGET)(void *, int *);
typedef HRESULT (__stdcall *WSTSET)(void *, int);
static void wst_on(void)
{
    void **w = NULL; void **vt; int lv = -1, sv = -1, st = -1; HRESULT hr;
    if (!g_wst) return;
    hr = IBaseFilter_QueryInterface(g_wst, &G_IID_WSTDEC, (void **) &w);
    L("WST Decoder IAMWstDecoder: hr=%08lX", hr);
    if (FAILED(hr) || !w) return;
    vt = *(void ***) w;
    ((WSTGET) vt[3])(w, &lv); ((WSTGET) vt[4])(w, &sv); ((WSTGET) vt[5])(w, &st);
    L("  level %d service %d state %d", lv, sv, st);
    hr = ((WSTSET) vt[6])(w, 1);
    ((WSTGET) vt[4])(w, &sv); ((WSTGET) vt[5])(w, &st);
    L("  SetServiceState(On) hr=%08lX -> service %d state %d", hr, sv, st);
    ((IUnknown *) w)->lpVtbl->Release((IUnknown *) w);
}

static void l21_on(void)
{
    IEnumFilters *ef; IBaseFilter *bf; ULONG got; L21 *l;
    if (FAILED(IGraphBuilder_EnumFilters(G, &ef))) return;
    while (IEnumFilters_Next(ef, 1, &bf, &got) == S_OK) {
        if (SUCCEEDED(IBaseFilter_QueryInterface(bf, &G_IID_L21, (void **) &l))) {
            int lv = -1, sv = -1, st = -1; HRESULT h1, h2;
            l->lpVtbl->GetDecoderLevel(l, &lv); l->lpVtbl->GetCurrentService(l, &sv); l->lpVtbl->GetServiceState(l, &st);
            L("Line 21 Decoder: level %d service %d state %d", lv, sv, st);
            h1 = l->lpVtbl->SetCurrentService(l, 1); h2 = l->lpVtbl->SetServiceState(l, 2);
            l->lpVtbl->GetCurrentService(l, &sv); l->lpVtbl->GetServiceState(l, &st);
            L("  SetCurrentService(CC1) hr=%08lX SetServiceState(On) hr=%08lX -> service %d state %d", h1, h2, sv, st);
            l->lpVtbl->Release(l);
        }
        IBaseFilter_Release(bf);
    }
    IEnumFilters_Release(ef);
}

/* IKsPropertySet (ksproxy.h), declared here */
typedef struct KPS KPS;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(KPS *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(KPS *);
    ULONG (STDMETHODCALLTYPE *Release)(KPS *);
    HRESULT (STDMETHODCALLTYPE *Set)(KPS *, REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD);
    HRESULT (STDMETHODCALLTYPE *Get)(KPS *, REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD, DWORD *);
    HRESULT (STDMETHODCALLTYPE *QuerySupported)(KPS *, REFGUID, DWORD, DWORD *);
} KPSVT;
struct KPS { KPSVT *lpVtbl; };
static const GUID G_IID_KPS = {0x31efac30,0x515c,0x11d0,{0xa9,0xaa,0x00,0xaa,0x00,0x61,0xbe,0x93}};
static const GUID G_KSPROPSETID_VBICodecFiltering = {0xcafeb0ca,0x8715,0x11d0,{0xbd,0x6a,0x00,0x35,0xc0,0xed,0xba,0xbe}};

/* the CC Decoder's (ccdecode.sys) codec filtering state: scan lines requested
   (1) and discovered (2), substreams requested (3) and discovered (4), statistics (5) */
/* KSPROPERTY_CONNECTION_ALLOCATORFRAMING (KSPROPSETID_Connection 3) of a pin
   and of the pin it is connected to: the buffers a kernel-to-kernel
   connection allocates (OptionsFlags, PoolType, Frames, FrameSize,
   FileAlignment, Reserved) */
static const GUID G_KSPROPSETID_Connection = {0x1d58c920,0xac9b,0x11cf,{0xa5,0xd6,0x28,0xdb,0x04,0xc1,0x00,0x00}};
/* through the pin's kernel handle (IKsObject::KsGetObjectHandle, vtable 3)
   and IOCTL_KS_PROPERTY: IKsPropertySet on a proxy pin does not pass this set on */
static const GUID G_IID_KsObject = {0x423c13a2,0x2070,0x11d0,{0x9e,0xf7,0x00,0xaa,0x00,0xa2,0x16,0xa1}};
typedef HANDLE (__stdcall *KSHANDLE)(void *);
static void framing1(const char *name, IPin *pin)
{
    static const int ids[4] = { 0, 2, 3, 6 };
    void **ko = NULL; HANDLE h; DWORD buf[64], got; int id, n; BOOL ok;
    struct { GUID Set; ULONG Id; ULONG Flags; } prop;
    if (FAILED(IPin_QueryInterface(pin, &G_IID_KsObject, (void **) &ko)) || !ko) { L("%s: no IKsObject (user-mode pin)", name); return; }
    h = ((KSHANDLE) (*(void ***) ko)[3])(ko);
    ((IUnknown *) ko)->lpVtbl->Release((IUnknown *) ko);
    L("%s: kernel handle %08lX", name, (DWORD) h);
    for (n = 0; n < 4; n++) { /* 0 state, 2 data format, 3 allocator framing, 6 framing ex */
        id = ids[n];
        memset(buf, 0, sizeof(buf)); got = 0;
        prop.Set = G_KSPROPSETID_Connection; prop.Id = id; prop.Flags = 1; /* GET */
        ok = DeviceIoControl(h, 0x002F0003, &prop, sizeof(prop), buf, sizeof(buf), &got, NULL);
        L("%s connection property %d: %s (%lu) %lu bytes: %08lX %08lX %08lX %08lX %08lX %08lX", name, id, ok ? "ok" : "failed",
          ok ? 0 : GetLastError(), got, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5]);
        if (id == 2 && ok && got >= 44 + 28) {
            DWORD *v = buf + 11; /* KSDATAFORMAT (44 bytes), then the KS_VBIINFOHEADER */
            L("    format: lines %lu-%lu rate %lu std %08lX samples %lu size %lu", v[0], v[1], v[2], v[7], v[8], v[10]);
        }
    }
}
static void framing(IPin *pin)
{
    IPin *to = NULL;
    if (!pin) return;
    framing1("VBI pin", pin);
    if (SUCCEEDED(IPin_ConnectedTo(pin, &to)) && to) { framing1("VBI pin's peer", to); IPin_Release(to); }
}

static void kps_dump(const char *name, IUnknown *u)
{
    KPS *k; DWORD buf[64], got; int id, i; HRESULT hr; char line[600], *q;
    if (FAILED(u->lpVtbl->QueryInterface(u, &G_IID_KPS, (void **) &k))) { L("%s: no IKsPropertySet", name); return; }
    for (id = 1; id <= 5; id++) {
        memset(buf, 0, sizeof(buf)); got = 0;
        hr = k->lpVtbl->Get(k, &G_KSPROPSETID_VBICodecFiltering, id, NULL, 0, buf, sizeof(buf), &got);
        q = line; q += sprintf(q, "%s property %d: hr=%08lX %lu bytes:", name, id, hr, got);
        for (i = 0; i < (int) (got / 4) && i < 32; i++) if (id == 5 || buf[i]) q += sprintf(q, " [%d]%08lX", i, buf[i]);
        L("%s", line);
    }
    k->lpVtbl->Release(k);
}

/* the VBI codec filtering properties of a codec: on the filter (the CC
   Decoder) or on its pins (the WST Codec) */
static void codec_stats1(const char *name, const WCHAR *wname)
{
    IBaseFilter *bf; IEnumPins *ep; IPin *pin; ULONG got; PIN_DIRECTION d; char pn[64]; int n = 0;
    if (FAILED(IGraphBuilder_FindFilterByName(G, wname, &bf))) { L("no %s in the graph", name); return; }
    kps_dump(name, (IUnknown *) bf);
    if (SUCCEEDED(IBaseFilter_EnumPins(bf, &ep))) {
        while (IEnumPins_Next(ep, 1, &pin, &got) == S_OK) {
            IPin_QueryDirection(pin, &d);
            sprintf(pn, "%s pin %d (%s)", name, n++, d == PINDIR_INPUT ? "in" : "out");
            kps_dump(pn, (IUnknown *) pin);
            IPin_Release(pin);
        }
        IEnumPins_Release(ep);
    }
    IBaseFilter_Release(bf);
}

static void codec_stats(void)
{
    codec_stats1("CC Decoder", L"CC Decoder");
    codec_stats1("WST Codec", L"WST Codec");
}

/* ISampleGrabber (qedit.h, DirectX 8), declared here */
typedef struct SG SG;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(SG *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(SG *);
    ULONG (STDMETHODCALLTYPE *Release)(SG *);
    HRESULT (STDMETHODCALLTYPE *SetOneShot)(SG *, BOOL);
    HRESULT (STDMETHODCALLTYPE *SetMediaType)(SG *, const AM_MEDIA_TYPE *);
    HRESULT (STDMETHODCALLTYPE *GetConnectedMediaType)(SG *, AM_MEDIA_TYPE *);
    HRESULT (STDMETHODCALLTYPE *SetBufferSamples)(SG *, BOOL);
    HRESULT (STDMETHODCALLTYPE *GetCurrentBuffer)(SG *, long *, long *);
    HRESULT (STDMETHODCALLTYPE *GetCurrentSample)(SG *, IMediaSample **);
    HRESULT (STDMETHODCALLTYPE *SetCallback)(SG *, void *, long);
} SGVT;
struct SG { SGVT *lpVtbl; };
static const GUID G_CLSID_SampleGrabber = {0xc1f400a0,0x3f08,0x11d3,{0x9f,0x0b,0x00,0x60,0x08,0x03,0x9e,0x37}};
static const GUID G_CLSID_NullRenderer  = {0xc1f400a4,0x3f08,0x11d3,{0x9f,0x0b,0x00,0x60,0x08,0x03,0x9e,0x37}};
static const GUID G_IID_SG = {0x6b652fff,0x11fe,0x4fce,{0x92,0xad,0x02,0x66,0xb5,0xd7,0xc7,0x8f}};
static SG *vbi_sg;

static IPin *first_pin(IBaseFilter *f, PIN_DIRECTION want);

/* the WST Decoder's renderer window: moved to the top left, in front, so a
   screenshot shows the teletext page */
static void wst_window(void)
{
    IPin *out, *to = NULL; PIN_INFO pi; IVideoWindow *vw; HRESULT hr;
    IEnumPins *ep; PIN_DIRECTION d; ULONG got;
    if (!g_wst || FAILED(IBaseFilter_EnumPins(g_wst, &ep))) return;
    out = NULL;
    while (!out && IEnumPins_Next(ep, 1, &out, &got) == S_OK) {
        IPin_QueryDirection(out, &d);
        if (d != PINDIR_OUTPUT) { IPin_Release(out); out = NULL; }
    }
    IEnumPins_Release(ep);
    if (!out) { L("WST Decoder: no output pin"); return; }
    hr = IPin_ConnectedTo(out, &to);
    if (SUCCEEDED(hr) && to && SUCCEEDED(IPin_QueryPinInfo(to, &pi)) && pi.pFilter) {
        hr = IBaseFilter_QueryInterface(pi.pFilter, &IID_IVideoWindow, (void **) &vw);
        L("WST renderer IVideoWindow: hr=%08lX", hr);
        if (SUCCEEDED(hr)) {
            hr = IVideoWindow_SetWindowPosition(vw, 0, 0, 640, 480); L("  SetWindowPosition hr=%08lX", hr);
            hr = IVideoWindow_SetWindowForeground(vw, -1); L("  SetWindowForeground hr=%08lX", hr);
            IVideoWindow_Release(vw);
        }
        IBaseFilter_Release(pi.pFilter);
    }
    if (to) IPin_Release(to);
    IPin_Release(out);
}

static IPin *first_pin(IBaseFilter *f, PIN_DIRECTION want)
{
    IEnumPins *ep; IPin *pin, *to; PIN_DIRECTION d; ULONG got;
    if (FAILED(IBaseFilter_EnumPins(f, &ep))) return NULL;
    while (IEnumPins_Next(ep, 1, &pin, &got) == S_OK) {
        IPin_QueryDirection(pin, &d);
        if (d == want && (to = NULL, FAILED(IPin_ConnectedTo(pin, &to)))) { IEnumPins_Release(ep); return pin; }
        if (d == want && to) IPin_Release(to);
        IPin_Release(pin);
    }
    IEnumPins_Release(ep);
    return NULL;
}

/* "pal": connect the capture filter's VBI pin straight to dst with its
   625-line media type (KS_VBIINFOHEADER StartLine 7); the builder would
   offer the first, 525-line one, which the driver refuses on PAL */
static HRESULT vbi_connect_pal(FLT *cap, IBaseFilter *dst)
{
    IEnumMediaTypes *em; AM_MEDIA_TYPE *mt; ULONG got; IPin *in; int i; HRESULT hr = E_FAIL;
    for (i = 0; i < cap->np; i++) if (cap->p[i].hascat && IsEqualGUID(&cap->p[i].cat, &G_PINCAT_VBI)) break;
    if (i == cap->np || (in = first_pin(dst, PINDIR_INPUT)) == NULL) return E_FAIL;
    if (FAILED(IPin_EnumMediaTypes(cap->p[i].pin, &em))) return E_FAIL;
    while (IEnumMediaTypes_Next(em, 1, &mt, &got) == S_OK) {
        int pal = mt->pbFormat && mt->cbFormat >= 8 && ((DWORD *) mt->pbFormat)[0] == 7;
        if (pal && FAILED(hr)) { hr = IGraphBuilder_ConnectDirect(G, cap->p[i].pin, in, mt); L("ConnectDirect VBI (lines 7-) -> filter: hr=%08lX", hr); }
        if (mt->pbFormat) CoTaskMemFree(mt->pbFormat);
        CoTaskMemFree(mt);
    }
    IEnumMediaTypes_Release(em); IPin_Release(in);
    if (SUCCEEDED(hr)) {
        IPin *to = NULL;
        HRESULT hc = IPin_ConnectedTo(cap->p[i].pin, &to);
        L("  VBI pin ConnectedTo: hr=%08lX", hc);
        if (to) IPin_Release(to);
    }
    return hr;
}

/* "pal": as ATI MMC's TV does (its ErrorLog: "SetVBIFormat: SetFormat: 10 on
   VBI pin"), set the VBI pin's format through IAMStreamConfig before anything
   connects it: the stream caps whose KS_VBIINFOHEADER VideoStandard has
   PAL_B (10h). After that the pin offers that type alone, and the driver
   captures VBI on 625 lines. */
static void vbi_setformat(FLT *cap, DWORD stdmask)
{
    IAMStreamConfig *sc; AM_MEDIA_TYPE *mt; int i, n = 0, sz = 0, k; HRESULT hr; BYTE caps[256];
    for (i = 0; i < cap->np; i++) if (cap->p[i].hascat && IsEqualGUID(&cap->p[i].cat, &G_PINCAT_VBI)) break;
    if (i == cap->np) { L("vbifmt: no VBI pin"); return; }
    hr = IPin_QueryInterface(cap->p[i].pin, &IID_IAMStreamConfig, (void **) &sc);
    L("vbifmt: VBI pin IAMStreamConfig hr=%08lX", hr);
    if (FAILED(hr)) return;
    hr = IAMStreamConfig_GetNumberOfCapabilities(sc, &n, &sz);
    L("vbifmt: %d capabilities (%d bytes) hr=%08lX", n, sz, hr);
    for (k = 0; k < n && sz <= (int) sizeof(caps); k++) {
        mt = NULL;
        hr = IAMStreamConfig_GetStreamCaps(sc, k, &mt, caps);
        if (FAILED(hr) || !mt) { L("vbifmt: caps %d hr=%08lX", k, hr); continue; }
        if (IsEqualGUID(&mt->formattype, &G_FMT_VBI) && mt->pbFormat && mt->cbFormat >= 44) {
            ULONG *v = (ULONG *) mt->pbFormat;
            L("vbifmt: caps %d lines %lu-%lu rate %lu std %08lX samples %lu size %lu", k, v[0], v[1], v[2], v[7], v[8], v[10]);
            if (v[7] & stdmask) {
                hr = IAMStreamConfig_SetFormat(sc, mt);
                L("vbifmt: SetFormat(caps %d) hr=%08lX", k, hr);
                k = n;
            }
        }
        if (mt->pbFormat) CoTaskMemFree(mt->pbFormat);
        if (mt->pUnk) IUnknown_Release(mt->pUnk);
        CoTaskMemFree(mt);
    }
    IAMStreamConfig_Release(sc);
}

/* vbiseq: a Sample Grabber callback (ISampleGrabberCB::SampleCB) that logs each
   VBI sample's AM_SAMPLE2_PROPERTIES (dwTypeSpecificFlags: KS_VIDEO_FLAG_FIELD1 1,
   FIELD2 2) and writes the first 120 buffers whole to C:\VBIS.BIN */
typedef struct SGCB SGCB;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(SGCB *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(SGCB *);
    ULONG (STDMETHODCALLTYPE *Release)(SGCB *);
    HRESULT (STDMETHODCALLTYPE *SampleCB)(SGCB *, double, IMediaSample *);
    HRESULT (STDMETHODCALLTYPE *BufferCB)(SGCB *, double, BYTE *, long);
} SGCBVT;
struct SGCB { SGCBVT *lpVtbl; };
static const GUID G_IID_SGCB = {0x0579154a,0x2b53,0x4994,{0xb0,0xd0,0xe7,0x73,0x14,0x8e,0xff,0x85}};
static int   seq_n;
static FILE *seq_f;
static HRESULT STDMETHODCALLTYPE sgcb_qi(SGCB *t, REFIID r, void **o)
{
    if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &G_IID_SGCB)) { *o = t; return S_OK; }
    *o = NULL; return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE sgcb_ref(SGCB *t) { (void) t; return 1; }
static HRESULT STDMETHODCALLTYPE sgcb_sample(SGCB *t, double tm, IMediaSample *ms)
{
    IMediaSample2 *m2; AM_SAMPLE2_PROPERTIES pr; BYTE *b = NULL; long n;
    (void) t;
    if (seq_n >= 120) return S_OK;
    memset(&pr, 0, sizeof(pr));
    if (SUCCEEDED(IMediaSample_QueryInterface(ms, &IID_IMediaSample2, (void **) &m2))) {
        IMediaSample2_GetProperties(m2, sizeof(pr), (BYTE *) &pr);
        IMediaSample2_Release(m2);
    }
    IMediaSample_GetPointer(ms, &b); n = IMediaSample_GetActualDataLength(ms);
    L("vbiseq %3d t=%ld ms len=%ld typeflags=%08lX sampleflags=%08lX", seq_n, (long) (tm * 1000.0), n, pr.dwTypeSpecificFlags, pr.dwSampleFlags);
    if (!seq_f) seq_f = fopen("C:/VBIS.BIN", "wb");
    if (seq_f && b) { fwrite(&n, 4, 1, seq_f); fwrite(&pr.dwTypeSpecificFlags, 4, 1, seq_f); fwrite(b, 1, n, seq_f); }
    if (++seq_n == 120 && seq_f) { fclose(seq_f); seq_f = NULL; }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE sgcb_buffer(SGCB *t, double tm, BYTE *b, long n) { (void) t; (void) tm; (void) b; (void) n; return S_OK; }
static SGCBVT sgcb_vt = { sgcb_qi, sgcb_ref, sgcb_ref, sgcb_sample, sgcb_buffer };
static SGCB   sgcb    = { &sgcb_vt };

/* wstfmt: what Philips' Teletext 1.3 (WSTDEC.DLL through Nogatech's VbiCallback.dll)
   does to the VBI pin once it is connected: GetFormat, line start times set to
   min 10000 / max 11000 / actual 10000, disconnect both ends, SetFormat, ConnectDirect
   again. Logs each step's result. */
static void vbi_wstfmt(FLT *cap)
{
    IAMStreamConfig *sc; AM_MEDIA_TYPE *mt = NULL; IPin *peer = NULL; int i; HRESULT hr;
    for (i = 0; i < cap->np; i++) if (cap->p[i].hascat && IsEqualGUID(&cap->p[i].cat, &G_PINCAT_VBI)) break;
    if (i == cap->np) { L("wstfmt: no VBI pin"); return; }
    hr = IPin_ConnectedTo(cap->p[i].pin, &peer); L("wstfmt: VBI pin ConnectedTo hr=%08lX", hr);
    hr = IPin_QueryInterface(cap->p[i].pin, &IID_IAMStreamConfig, (void **) &sc);
    L("wstfmt: IAMStreamConfig hr=%08lX", hr);
    if (FAILED(hr)) return;
    hr = IAMStreamConfig_GetFormat(sc, &mt); L("wstfmt: GetFormat hr=%08lX", hr);
    if (SUCCEEDED(hr) && mt && mt->pbFormat && mt->cbFormat >= 44) {
        ULONG *v = (ULONG *) mt->pbFormat;
        L("wstfmt: format lines %lu-%lu rate %lu start min %lu max %lu actual %lu end %lu std %08lX samples %lu stride %lu size %lu",
          v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10]);
        v[3] = 10000; v[4] = 11000; v[5] = 10000;
        mt->lSampleSize = v[10];
        if (peer) {
            hr = IGraphBuilder_Disconnect(G, cap->p[i].pin); L("wstfmt: Disconnect VBI pin hr=%08lX", hr);
            hr = IGraphBuilder_Disconnect(G, peer); L("wstfmt: Disconnect peer hr=%08lX", hr);
        }
        hr = IAMStreamConfig_SetFormat(sc, mt); L("wstfmt: SetFormat(start 10000) hr=%08lX", hr);
        if (peer) { hr = IGraphBuilder_ConnectDirect(G, cap->p[i].pin, peer, NULL); L("wstfmt: ConnectDirect again hr=%08lX", hr); }
        if (SUCCEEDED(IAMStreamConfig_GetFormat(sc, &mt)) && mt && mt->pbFormat) {
            v = (ULONG *) mt->pbFormat;
            L("wstfmt: format now start min %lu max %lu actual %lu end %lu", v[3], v[4], v[5], v[6]);
        }
    }
    if (peer) IPin_Release(peer);
    IAMStreamConfig_Release(sc);
}

/* vbidump: the VBI pin through a Sample Grabber into a Null Renderer */
static void vbi_grab(ICaptureGraphBuilder2 *cb, FLT *cap, int pal)
{
    IBaseFilter *g = NULL, *n = NULL; HRESULT hr;
    hr = CoCreateInstance(&G_CLSID_SampleGrabber, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **) &g);
    L("Sample Grabber: hr=%08lX", hr); if (FAILED(hr)) return;
    hr = CoCreateInstance(&G_CLSID_NullRenderer, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **) &n);
    L("Null Renderer: hr=%08lX", hr); if (FAILED(hr)) return;
    IGraphBuilder_AddFilter(G, g, L"VBI Grabber"); IGraphBuilder_AddFilter(G, n, L"VBI Null");
    IBaseFilter_QueryInterface(g, &G_IID_SG, (void **) &vbi_sg);
    vbi_sg->lpVtbl->SetBufferSamples(vbi_sg, TRUE);
    if (strstr(GetCommandLineA(), "vbiseq"))
        L("SetCallback(SampleCB) hr=%08lX", vbi_sg->lpVtbl->SetCallback(vbi_sg, &sgcb, 0));
    if (pal) {
        /* The grabber hangs off the Tee/Sink-to-Sink Converter that the VBI
           codecs' graph put on the VBI pin (ttx or cc first). Straight on the
           VBI pin it fails: connecting the grabber's output makes the graph
           reconnect its input, and the driver refuses the VBI pin's
           reconnection on PAL, leaving it unconnected. */
        IBaseFilter *tee = NULL; IPin *o = NULL, *in = NULL;
        hr = IGraphBuilder_FindFilterByName(G, L"Tee/Sink-to-Sink Converter", &tee);
        L("Tee/Sink-to-Sink Converter in the graph: hr=%08lX", hr);
        if (SUCCEEDED(hr)) {
            o = first_pin(tee, PINDIR_OUTPUT); in = first_pin(g, PINDIR_INPUT);
            hr = (o && in) ? IGraphBuilder_Connect(G, o, in) : E_FAIL;
            L("Connect tee -> grabber: hr=%08lX", hr);
            if (o) IPin_Release(o);
            if (in) IPin_Release(in);
            IBaseFilter_Release(tee);
        } else {
            /* no codec graph: straight on the VBI pin, as without pal (the
               pin's format was set by vbi_setformat) */
            hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_VBI, NULL, (IUnknown *) cap->f, g, n);
            L("RenderStream VBI -> grabber -> null: hr=%08lX", hr);
            return;
        }
        if (SUCCEEDED(hr)) {
            o = first_pin(g, PINDIR_OUTPUT); in = first_pin(n, PINDIR_INPUT);
            hr = (o && in) ? IGraphBuilder_ConnectDirect(G, o, in, NULL) : E_FAIL;
            L("ConnectDirect grabber -> null: hr=%08lX", hr);
            if (o) IPin_Release(o);
            if (in) IPin_Release(in);
        }
    } else
        hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_VBI, NULL, (IUnknown *) cap->f, g, n);
    L("RenderStream VBI -> grabber -> null: hr=%08lX", hr);
}

static void vbi_save(void)
{
    static char b[65536]; long sz = sizeof(b); HRESULT hr; FILE *f;
    if (!vbi_sg) return;
    hr = vbi_sg->lpVtbl->GetCurrentBuffer(vbi_sg, &sz, (long *) b);
    L("GetCurrentBuffer hr=%08lX %ld bytes", hr, sz);
    if (SUCCEEDED(hr) && (f = fopen("C:/VBI.BIN", "wb")) != NULL) { fwrite(b, 1, sz, f); fclose(f); }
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
            if (strstr(cmd, "pal")) { hr = IAMAnalogVideoDecoder_put_TVFormat(vd, 0x10); L("decoder put_TVFormat(PAL_B) hr=%08lX", hr); }
            hr = IAMAnalogVideoDecoder_get_TVFormat(vd, &st); L("decoder TVFormat hr=%08lX %08lX", hr, st);
            hr = IAMAnalogVideoDecoder_get_NumberOfLines(vd, &lines); L("decoder lines hr=%08lX %ld", hr, lines);
            hr = IAMAnalogVideoDecoder_get_HorizontalLocked(vd, &lock); L("decoder HLocked hr=%08lX %ld", hr, lock);
            IAMAnalogVideoDecoder_Release(vd);
        }
    }
    if (!cap) { L("no capture filter with capture/videoport pins"); goto done; }
    L("capture filter: '%s'", cap->name);
    if (strstr(cmd, "pal")) vbi_setformat(cap, 0x10);
    else if (strstr(cmd, "ntscfmt")) vbi_setformat(cap, 0x01); /* NTSC_M: the 525-line caps, set the same way */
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
        if (strstr(cmd, "vbidump") && !strstr(cmd, "pal")) vbi_grab(cb, cap, 0);
        if (strstr(cmd, "wstfmt")) vbi_wstfmt(cap);
        if (strstr(cmd, "cc")) {
            hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_CC, NULL, (IUnknown *) cap->f, NULL, NULL);
            L("RenderStream CC: hr=%08lX", hr);
            if (FAILED(hr)) {
                hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_VBI, NULL, (IUnknown *) cap->f, NULL, NULL);
                L("RenderStream VBI (codecs, CC, line 21): hr=%08lX", hr);
            }
        }
        if (strstr(cmd, "ttx")) {
            IBaseFilter *wst = NULL, *codec = NULL; int nf0 = NF, k;
            if (strstr(cmd, "notee")) hr = E_FAIL; /* straight VBI pin -> WST Codec */
            else {
                hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_TTX, NULL, (IUnknown *) cap->f, NULL, NULL);
                L("RenderStream TELETEXT: hr=%08lX", hr);
            }
            if (FAILED(hr)) {
                hr = CoCreateInstance(&G_CLSID_WSTDEC, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **) &wst);
                L("WST Decoder filter: hr=%08lX", hr);
                if (SUCCEEDED(hr)) {
                    hr = IGraphBuilder_AddFilter(G, wst, L"WST Decoder"); L("  AddFilter hr=%08lX", hr);
                    /* through the Tee/Sink-to-Sink Converter and the WST Codec, which
                       the builder does not find by itself: the VBI codecs are loaded
                       (KSCATEGORY_VBICODEC) and the one named WST is put in between */
                    load_cat(de, &G_KSCAT_VBICODEC, "vbicodec");
                    for (k = nf0; k < NF; k++) {
                        if (strstr(F[k].name, "WST")) codec = F[k].f;
                        else { hr = IGraphBuilder_RemoveFilter(G, F[k].f); L("  removed codec '%s': hr=%08lX", F[k].name, hr); }
                    }
                    if (codec && strstr(cmd, "viagrab")) {
                        /* "viagrab": the VBI pin -> Sample Grabber (user mode, as the
                           vbidump graph that does get PAL VBI) -> WST Codec */
                        IBaseFilter *sg = NULL;
                        hr = CoCreateInstance(&G_CLSID_SampleGrabber, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **) &sg);
                        L("Sample Grabber: hr=%08lX", hr);
                        if (SUCCEEDED(hr)) {
                            IGraphBuilder_AddFilter(G, sg, L"VBI Grabber");
                            IBaseFilter_QueryInterface(sg, &G_IID_SG, (void **) &vbi_sg);
                            vbi_sg->lpVtbl->SetBufferSamples(vbi_sg, TRUE);
                            hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_VBI, NULL, (IUnknown *) cap->f, sg, codec);
                            L("RenderStream VBI -> grabber -> WST Codec: hr=%08lX", hr);
                        }
                        hr = ICaptureGraphBuilder2_RenderStream(cb, NULL, NULL, (IUnknown *) codec, NULL, wst);
                        L("RenderStream WST Codec -> WST Decoder: hr=%08lX", hr);
                    } else if (codec) {
                        hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_VBI, NULL, (IUnknown *) cap->f, NULL, codec);
                        L("RenderStream VBI -> WST Codec: hr=%08lX", hr);
                        if (FAILED(hr)) {
                            /* by hand: the VBI pin through the graph's intelligent connect */
                            IPin *in = first_pin(codec, PINDIR_INPUT); int v;
                            for (v = 0; v < cap->np; v++) if (cap->p[v].hascat && IsEqualGUID(&cap->p[v].cat, &G_PINCAT_VBI)) break;
                            if (in && v < cap->np) {
                                IBaseFilter *tee0 = NULL;
                                /* "notee": the builder's Tee/Sink-to-Sink Converter off the
                                   VBI pin, which then goes straight to the codec (through
                                   the Tee the ATI driver never starts the PAL VBI stream) */
                                if (strstr(cmd, "notee") && SUCCEEDED(IGraphBuilder_FindFilterByName(G, L"Tee/Sink-to-Sink Converter", &tee0))) {
                                    L("  removed the Tee: hr=%08lX", IGraphBuilder_RemoveFilter(G, tee0));
                                    IBaseFilter_Release(tee0);
                                }
                                hr = IGraphBuilder_ConnectDirect(G, cap->p[v].pin, in, NULL);
                                L("ConnectDirect VBI pin -> WST Codec: hr=%08lX", hr);
                                if (FAILED(hr)) { hr = IGraphBuilder_Connect(G, cap->p[v].pin, in); L("Connect VBI pin -> WST Codec: hr=%08lX", hr); }
                            }
                            if (in) IPin_Release(in);
                        }
                        if (FAILED(hr)) {
                            /* the failed TELETEXT render left the VBI pin on a
                               Tee/Sink-to-Sink Converter (as MMC's own graph has it):
                               the WST Codec goes on the Tee's free output */
                            IBaseFilter *tee = NULL, *ccd = NULL;
                            if (SUCCEEDED(IGraphBuilder_FindFilterByName(G, L"Tee/Sink-to-Sink Converter", &tee))) {
                                hr = ICaptureGraphBuilder2_RenderStream(cb, NULL, NULL, (IUnknown *) tee, NULL, codec);
                                L("RenderStream Tee -> WST Codec: hr=%08lX", hr);
                                {   /* what each side of the VBI path took */
                                    IPin *ps[2]; int q; AM_MEDIA_TYPE cm; int v;
                                    for (v = 0; v < cap->np; v++) if (cap->p[v].hascat && IsEqualGUID(&cap->p[v].cat, &G_PINCAT_VBI)) break;
                                    ps[0] = v < cap->np ? cap->p[v].pin : NULL;
                                    { IEnumPins *ep; IPin *pp; ULONG got; PIN_DIRECTION d; ps[1] = NULL;
                                      if (SUCCEEDED(IBaseFilter_EnumPins(codec, &ep))) {
                                          while (!ps[1] && IEnumPins_Next(ep, 1, &pp, &got) == S_OK) {
                                              IPin_QueryDirection(pp, &d); if (d == PINDIR_INPUT) ps[1] = pp; else IPin_Release(pp);
                                          }
                                          IEnumPins_Release(ep);
                                      } }
                                    for (q = 0; q < 2; q++) {
                                        if (!ps[q]) continue;
                                        memset(&cm, 0, sizeof(cm));
                                        hr = IPin_ConnectionMediaType(ps[q], &cm);
                                        if (SUCCEEDED(hr) && cm.pbFormat && cm.cbFormat >= 44) {
                                            ULONG *f = (ULONG *) cm.pbFormat;
                                            L("  %s connection: lines %lu-%lu rate %lu std %08lX samples %lu size %lu", q ? "WST Codec input" : "VBI pin",
                                              f[0], f[1], f[2], f[7], f[8], f[10]);
                                        } else L("  %s connection: hr=%08lX", q ? "WST Codec input" : "VBI pin", hr);
                                        if (cm.pbFormat) CoTaskMemFree(cm.pbFormat);
                                        if (cm.pUnk) IUnknown_Release(cm.pUnk);
                                    }
                                    if (ps[1]) IPin_Release(ps[1]);
                                }
                                IBaseFilter_Release(tee);
                            }
                            if (SUCCEEDED(IGraphBuilder_FindFilterByName(G, L"CC Decoder", &ccd))) {
                                L("  removed stray CC Decoder: hr=%08lX", IGraphBuilder_RemoveFilter(G, ccd));
                                IBaseFilter_Release(ccd);
                            }
                        }
                        hr = ICaptureGraphBuilder2_RenderStream(cb, NULL, NULL, (IUnknown *) codec, NULL, wst);
                        L("RenderStream WST Codec -> WST Decoder: hr=%08lX", hr);
                    } else {
                        L("no WST Codec among the VBI codecs");
                        hr = ICaptureGraphBuilder2_RenderStream(cb, &G_PINCAT_VBI, NULL, (IUnknown *) cap->f, NULL, wst);
                    }
                    if (FAILED(hr) && strstr(cmd, "pal")) hr = vbi_connect_pal(cap, wst);
                    L("RenderStream VBI -> WST Decoder: hr=%08lX", hr);
                    hr = ICaptureGraphBuilder2_RenderStream(cb, NULL, NULL, (IUnknown *) wst, NULL, NULL);
                    L("RenderStream WST Decoder -> renderer: hr=%08lX", hr);
                    g_wst = wst;
                }
            }
        }
        if (strstr(cmd, "teegrab")) {
            /* "teegrab": the VBI pin -> the KS Tee (MSTEE, from KSCATEGORY_SPLITTER)
               by hand, with no codec after it; vbidump then hangs the grabber on it */
            int nf0 = NF, k, v; IPin *in;
            load_cat(de, &G_KSCAT_SPLITTER, "splitter");
            for (v = 0; v < cap->np; v++) if (cap->p[v].hascat && IsEqualGUID(&cap->p[v].cat, &G_PINCAT_VBI)) break;
            for (k = nf0; k < NF; k++) {
                L("  splitter '%s'", F[k].name);
                if (v < cap->np && (in = first_pin(F[k].f, PINDIR_INPUT)) != NULL) {
                    hr = IGraphBuilder_ConnectDirect(G, cap->p[v].pin, in, NULL);
                    L("ConnectDirect VBI pin -> '%s': hr=%08lX", F[k].name, hr);
                    IPin_Release(in);
                    if (SUCCEEDED(hr)) break;
                }
            }
        }
        if (strstr(cmd, "vbidump") && strstr(cmd, "pal")) vbi_grab(cb, cap, 1);
    }
    dump_graph();
    for (i = 0; i < cap->np; i++) if (cap->p[i].hascat && IsEqualGUID(&cap->p[i].cat, &G_PINCAT_VBI)) framing(cap->p[i].pin);
    l21_on();
    wst_on();
    if (!norun && SUCCEEDED(IGraphBuilder_QueryInterface(G, &IID_IMediaControl, (void **) &mc))) {
        OAFilterState st = -1; DWORD t0; MSG msg;
        hr = IMediaControl_Run(mc); L("Run hr=%08lX", hr);
        wst_window();
        for (i = 0; i < cap->np; i++) if (cap->p[i].hascat && IsEqualGUID(&cap->p[i].cat, &G_PINCAT_VBI)) { Sleep(1500); framing(cap->p[i].pin); }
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
        codec_stats();
        vbi_save();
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
