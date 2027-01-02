// SPDX-License-Identifier: BSD-2-Clause-Patent
// CoreBrightness / AOD brightness bridge for Meizu 20 Classic (m2381, SM8550, iOS 27 V57AP).
// Runs exclusively inside backboardd (loaded as part of NativeAdrenoMetal.bundle):
//   1. Forces physical brightness control in -[BrightnessSystemInternal initBLControl:]
//      (mode 3 -> 1) so ADT vmm-present=1 does not select VMBLControl.
//   2. Answers NO for CBAODState.isAODSupported / CBAODModule.aodEnabled and disables
//      DisplaySyncBrightnessTransactions on CBDisplayModuleiOS so CoreBrightness does not
//      stall waiting on nonexistent Apple DCE / Always-On hardware transactions.
//   3. Forwards slider/brightness/power/dim property writes directly to AppleARMBacklight
//      (M2381Backlight) via IORegistryEntrySetCFProperty ("m2381-slider",
//      "m2381-display-power", "m2381-dim-factor", "m2381-bl-diag").
//
// Built with -fobjc-arc -fno-exceptions -fno-objc-exceptions -fno-objc-msgsend-selector-stubs.

#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/log.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace {

static int gAodHooks = 0;
static int gBlPropHooks = 0;
static int gBlCopyHooks = 0;
static int gBlSliders = 0;
static int gBlCopyFixes = 0;
static int gBlOffs = 0;
static int gBlOns = 0;
static int gBlInitModeHooked = 0;
static double gLastBrightness = 0.5;
static double gLastSentLevel = -1.0;
static BOOL gHasBrightness = NO;
static BOOL gDisplayOn = YES;

static unsigned gBlService = 0;
static int (*gSetCFProp)(unsigned, void *, void *) = nullptr;

static void m2381EnsureBacklightService(void) {
    if (gBlService && gSetCFProp) return;
    static void *iokit = nullptr;
    if (!iokit) iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_LOCAL);
    if (!iokit) return;
    if (!gSetCFProp) {
        gSetCFProp = reinterpret_cast<int (*)(unsigned, void *, void *)>(
            dlsym(iokit, "IORegistryEntrySetCFProperty"));
    }
    auto matching = reinterpret_cast<void *(*)(const char *)>(dlsym(iokit, "IOServiceMatching"));
    auto getService = reinterpret_cast<unsigned (*)(unsigned, void *)>(dlsym(iokit, "IOServiceGetMatchingService"));
    if (!gSetCFProp || !matching || !getService) return;
    unsigned svc = getService(0, matching("AppleARMBacklight"));
    if (svc) gBlService = svc;
}

static void m2381SendBacklightU32(NSString *key, uint32_t value) {
    m2381EnsureBacklightService();
    if (!gBlService || !gSetCFProp) return;
    NSNumber *num = [NSNumber numberWithUnsignedInt:value];
    gSetCFProp(gBlService, (__bridge void *)key, (__bridge void *)num);
}

static void m2381SendBacklightDiag(NSString *msg) {
    static int sent = 0;
    if (!msg || __atomic_fetch_add(&sent, 1, __ATOMIC_RELAXED) >= 48) return;
    m2381EnsureBacklightService();
    if (!gBlService || !gSetCFProp) return;
    gSetCFProp(gBlService, (__bridge void *)@"m2381-bl-diag", (__bridge void *)msg);
}

static BOOL m2381IsBrightnessKey(id keyObj) {
    if (![keyObj isKindOfClass:[NSString class]]) return NO;
    NSString *key = (NSString *)keyObj;
    return [key isEqualToString:@"DisplayBrightness"] ||
           [key isEqualToString:@"DisplayBrightness2"] ||
           [key isEqualToString:@"DisplayBrightnessTarget"] ||
           [key isEqualToString:@"DisplayBrightnessSliderPosition"] ||
           [key isEqualToString:@"Brightness"] ||
           [key isEqualToString:@"DisplayBrightnessAuto"] ||
           [key isEqualToString:@"DisplayNitsKey"] ||
           [key isEqualToString:@"DisplayBrightnessNits"];
}

static NSString *m2381DescribeVal(id val) {
    if (!val) return @"nil";
    if ([val isKindOfClass:[NSNumber class]]) {
        return [NSString stringWithFormat:@"num(%.3f)", [(NSNumber *)val doubleValue]];
    }
    if ([val isKindOfClass:[NSDictionary class]]) {
        NSDictionary *d = (NSDictionary *)val;
        NSArray *keys = [d allKeys];
        NSMutableString *s = [NSMutableString stringWithString:@"dict{"];
        NSUInteger count = [keys count];
        for (NSUInteger i = 0; i < count; ++i) {
            if (i >= 5) {
                [s appendString:@",.."];
                break;
            }
            if (i > 0) [s appendString:@","];
            id k = [keys objectAtIndex:i];
            id v = [d objectForKey:k];
            if ([v isKindOfClass:[NSNumber class]]) {
                [s appendFormat:@"%@=%.3f", k, [(NSNumber *)v doubleValue]];
            } else {
                [s appendFormat:@"%@=%s", k, object_getClassName(v)];
            }
        }
        [s appendString:@"}"];
        return s;
    }
    return [NSString stringWithFormat:@"%s", object_getClassName(val)];
}

static id m2381PatchBrightnessResult(id keyObj, id result) {
    if (!m2381IsBrightnessKey(keyObj)) return result;
    if (!gHasBrightness || gLastBrightness <= 0.005 || !result) return result;
    const double nits = 2.0 + 498.0 * gLastBrightness * gLastBrightness * gLastBrightness;
    if ([result isKindOfClass:[NSNumber class]]) {
        if ([(NSNumber *)result doubleValue] < 0.001) {
            ++gBlCopyFixes;
            NSString *k = (NSString *)keyObj;
            if ([k containsString:@"Nits"]) return [NSNumber numberWithDouble:nits];
            return [NSNumber numberWithDouble:gLastBrightness];
        }
    } else if ([result isKindOfClass:[NSDictionary class]]) {
        NSDictionary *dict = (NSDictionary *)result;
        NSString *const fracKeys[] = {
            @"Brightness", @"DisplayBrightness", @"DisplayBrightnessSliderPosition", @"BrightnessLevel",
        };
        NSString *const nitsKeys[] = {
            @"NitsPhysical", @"Nits", @"DisplayBrightnessNits",
        };
        BOOL changed = NO;
        NSMutableDictionary *patched = nil;
        for (size_t i = 0; i < sizeof(fracKeys) / sizeof(fracKeys[0]); ++i) {
            NSString *fk = fracKeys[i];
            id v = [dict objectForKey:fk];
            if ([v isKindOfClass:[NSNumber class]] && [(NSNumber *)v doubleValue] < 0.001) {
                if (!patched) patched = [dict mutableCopy];
                [patched setObject:[NSNumber numberWithDouble:gLastBrightness] forKey:fk];
                changed = YES;
            }
        }
        for (size_t i = 0; i < sizeof(nitsKeys) / sizeof(nitsKeys[0]); ++i) {
            NSString *nk = nitsKeys[i];
            id v = [dict objectForKey:nk];
            if ([v isKindOfClass:[NSNumber class]] && [(NSNumber *)v doubleValue] < 0.001) {
                if (!patched) patched = [dict mutableCopy];
                [patched setObject:[NSNumber numberWithDouble:nits] forKey:nk];
                changed = YES;
            }
        }
        if (changed) {
            ++gBlCopyFixes;
            return patched;
        }
    }
    return result;
}

static double m2381NitsToSliderLevel(double nits) {
    if (nits <= 2.0) return 0.0;
    if (nits >= 500.0) return 1.0;
    return cbrt((nits - 2.0) / 498.0);
}

static double m2381ExtractBrightnessLevel(id keyObj, id val) {
    if (!val) return -1.0;
    NSString *key = [keyObj isKindOfClass:[NSString class]] ? (NSString *)keyObj : nil;
    if ([val isKindOfClass:[NSNumber class]]) {
        double d = [(NSNumber *)val doubleValue];
        if (!isfinite(d) || d < 0.0) return -1.0;
        if (key && [key containsString:@"Nits"]) return m2381NitsToSliderLevel(d);
        if (d <= 1.0) return d;
        if (d <= 2000.0) return m2381NitsToSliderLevel(d);
        return -1.0;
    }
    if ([val isKindOfClass:[NSDictionary class]]) {
        NSDictionary *dict = (NSDictionary *)val;
        id b = [dict objectForKey:@"Brightness"];
        if (!b) b = [dict objectForKey:@"DisplayBrightness"];
        if (!b) b = [dict objectForKey:@"DisplayBrightnessSliderPosition"];
        if (!b) b = [dict objectForKey:@"BrightnessLevel"];
        if ([b isKindOfClass:[NSNumber class]]) {
            double d = [(NSNumber *)b doubleValue];
            if (isfinite(d) && d >= 0.0 && d <= 1.0) return d;
        }
        id n = [dict objectForKey:@"NitsPhysical"];
        if (!n) n = [dict objectForKey:@"Nits"];
        if (!n) n = [dict objectForKey:@"DisplayBrightnessNits"];
        if (!n) n = [dict objectForKey:@"SDRBrightness"];
        if ([n isKindOfClass:[NSNumber class]]) {
            double d = [(NSNumber *)n doubleValue];
            if (isfinite(d) && d > 0.0 && d <= 2000.0) return m2381NitsToSliderLevel(d);
        }
    }
    return -1.0;
}

static double m2381ExtractSliderFraction(id keyObj, id val) {
    if (!val) return -1.0;
    NSString *key = [keyObj isKindOfClass:[NSString class]] ? (NSString *)keyObj : nil;
    if (key && [key containsString:@"Nits"]) return -1.0;
    if ([val isKindOfClass:[NSNumber class]]) {
        double d = [(NSNumber *)val doubleValue];
        if (isfinite(d) && d >= 0.0 && d <= 1.0) return d;
        return -1.0;
    }
    if ([val isKindOfClass:[NSDictionary class]]) {
        NSDictionary *dict = (NSDictionary *)val;
        id b = [dict objectForKey:@"Brightness"];
        if (!b) b = [dict objectForKey:@"DisplayBrightness"];
        if (!b) b = [dict objectForKey:@"DisplayBrightnessSliderPosition"];
        if (!b) b = [dict objectForKey:@"BrightnessLevel"];
        if ([b isKindOfClass:[NSNumber class]]) {
            double d = [(NSNumber *)b doubleValue];
            if (isfinite(d) && d >= 0.0 && d <= 1.0) return d;
        }
    }
    return -1.0;
}

static void m2381ForwardAutoBrightness(id keyObj, id val) {
    if (!gDisplayOn) return;
    NSString *key = [keyObj isKindOfClass:[NSString class]] ? (NSString *)keyObj : nil;
    if (key && [key isEqualToString:@"DisplayBrightnessAuto"]) return;
    const double level = m2381ExtractSliderFraction(keyObj, val);
    if (level < 0.002 || level > 1.0) return;
    if (gLastSentLevel >= 0.0 && fabs(level - gLastSentLevel) < 0.0015) return;
    gLastBrightness = level;
    gHasBrightness = YES;
    gLastSentLevel = level;
    uint32_t scaled = static_cast<uint32_t>(level * 65535.0 + 0.5);
    if (scaled > 65535u) scaled = 65535u;
    ++gBlSliders;
    m2381SendBacklightU32(@"m2381-slider", scaled);
}

static void m2381ObserveBrightnessProp(id keyObj, id propObj) {
    if (![keyObj isKindOfClass:[NSString class]]) return;
    NSString *key = (NSString *)keyObj;
    if ([key isEqualToString:@"DisplayBrightness"] ||
        [key isEqualToString:@"DisplayBrightness2"] ||
        [key isEqualToString:@"DisplayBrightnessTarget"]) {
        double level = m2381ExtractBrightnessLevel(keyObj, propObj);
        if (level >= 0.0 && level <= 1.0) {
            gLastBrightness = level;
            gHasBrightness = YES;
            gLastSentLevel = level;
            uint32_t scaled = static_cast<uint32_t>(level * 65535.0 + 0.5);
            if (scaled > 65535u) scaled = 65535u;
            ++gBlSliders;
            if (gBlSliders <= 3) {
                m2381SendBacklightDiag([NSString stringWithFormat:@"slider#%d %@=%@ -> %u",
                                        gBlSliders, key, m2381DescribeVal(propObj), scaled]);
            }
            m2381SendBacklightU32(@"m2381-slider", scaled);
        }
    } else if ([key isEqualToString:@"DisplayBrightnessFactor"] ||
               [key isEqualToString:@"DisplayBrightnessFactorWithFade"]) {
        double factor = -1.0;
        if ([propObj isKindOfClass:[NSNumber class]]) {
            factor = [(NSNumber *)propObj doubleValue];
        } else if ([propObj isKindOfClass:[NSDictionary class]]) {
            NSDictionary *dict = (NSDictionary *)propObj;
            id f = [dict objectForKey:@"DisplayBrightnessFactor"];
            if (!f) f = [dict objectForKey:@"Factor"];
            if ([f isKindOfClass:[NSNumber class]]) factor = [(NSNumber *)f doubleValue];
        }
        if (factor >= 0.0) {
            const BOOL on = factor > 0.001;
            const BOOL wasOn = gDisplayOn;
            gDisplayOn = on;
            if (on) {
                uint32_t dimScaled = factor >= 0.999 ? 65535u : static_cast<uint32_t>(factor * 65535.0 + 0.5);
                if (!wasOn) {
                    ++gBlOns;
                    m2381SendBacklightDiag([NSString stringWithFormat:@"pwrON %@=%@", key, m2381DescribeVal(propObj)]);
                    m2381SendBacklightU32(@"m2381-display-power", 1u);
                }
                if (dimScaled < 65535u || wasOn) {
                    m2381SendBacklightU32(@"m2381-dim-factor", dimScaled);
                }
            } else {
                ++gBlOffs;
                m2381SendBacklightDiag([NSString stringWithFormat:@"pwrOFF %@=%@", key, m2381DescribeVal(propObj)]);
                m2381SendBacklightU32(@"m2381-display-power", 0u);
            }
        }
    } else if ([key isEqualToString:@"DisplayMode"] ||
               [key isEqualToString:@"DisplayPower"] ||
               [key isEqualToString:@"DisplayState"]) {
        if ([propObj isKindOfClass:[NSNumber class]]) {
            const long long val = [(NSNumber *)propObj longLongValue];
            const BOOL on = val != 0;
            gDisplayOn = on;
            if (on) ++gBlOns; else ++gBlOffs;
            m2381SendBacklightDiag([NSString stringWithFormat:@"mode %@=%lld", key, val]);
            m2381SendBacklightU32(@"m2381-display-power", on ? 1u : 0u);
        }
    }
}

static void m2381HookBoolGetterNo(const char *clsName, const char *selName) {
    Class c = objc_getClass(clsName);
    SEL sel = sel_registerName(selName);
    Method m = c ? class_getInstanceMethod(c, sel) : nullptr;
    if (!m) return;
    method_setImplementation(m, imp_implementationWithBlock(^BOOL(id selfObj) {
        (void)selfObj;
        return NO;
    }));
    ++gAodHooks;
}

static void m2381HookNotifyMethods(Class cls) {
    if (!cls) return;
    unsigned int count = 0;
    Method *list = class_copyMethodList(cls, &count);
    if (!list) return;
    for (unsigned int i = 0; i < count; ++i) {
        Method m = list[i];
        SEL sel = method_getName(m);
        const char *name = sel_getName(sel);
        if (!name) continue;
        const BOOL isNotif = !strncmp(name, "notifyClientsForProperty", 24) ||
                             !strncmp(name, "sendNotification", 16) ||
                             !strncmp(name, "notifyPropertyChanged", 21);
        if (!isNotif) continue;
        const unsigned int nargs = method_getNumberOfArguments(m);
        if (nargs != 4 && nargs != 5) continue;
        char rtype[16] = "", a2[16] = "", a3[16] = "", a4[16] = "";
        method_getReturnType(m, rtype, sizeof(rtype));
        method_getArgumentType(m, 2, a2, sizeof(a2));
        method_getArgumentType(m, 3, a3, sizeof(a3));
        if (nargs == 5) method_getArgumentType(m, 4, a4, sizeof(a4));
        if (rtype[0] != 'v' || a2[0] != '@' || a3[0] != '@') continue;
        if (nargs == 4) {
            __block void (*orig)(id, SEL, id, id) =
                reinterpret_cast<void (*)(id, SEL, id, id)>(method_getImplementation(m));
            method_setImplementation(m, imp_implementationWithBlock(^void(id selfObj, id arg0, id arg1) {
                if (m2381IsBrightnessKey(arg0)) {
                    m2381ForwardAutoBrightness(arg0, arg1);
                    orig(selfObj, sel, arg0, m2381PatchBrightnessResult(arg0, arg1));
                } else if (m2381IsBrightnessKey(arg1)) {
                    m2381ForwardAutoBrightness(arg1, arg0);
                    orig(selfObj, sel, m2381PatchBrightnessResult(arg1, arg0), arg1);
                } else {
                    orig(selfObj, sel, arg0, arg1);
                }
            }));
        } else {
            if (a4[0] != '@') continue;
            __block void (*orig)(id, SEL, id, id, id) =
                reinterpret_cast<void (*)(id, SEL, id, id, id)>(method_getImplementation(m));
            method_setImplementation(m, imp_implementationWithBlock(^void(id selfObj, id arg0, id arg1, id arg2) {
                if (m2381IsBrightnessKey(arg0)) {
                    m2381ForwardAutoBrightness(arg0, arg1);
                    orig(selfObj, sel, arg0, m2381PatchBrightnessResult(arg0, arg1), arg2);
                } else if (m2381IsBrightnessKey(arg1)) {
                    m2381ForwardAutoBrightness(arg1, arg0);
                    orig(selfObj, sel, m2381PatchBrightnessResult(arg1, arg0), arg1, arg2);
                } else {
                    orig(selfObj, sel, arg0, arg1, arg2);
                }
            }));
        }
        ++gBlCopyHooks;
    }
    free(list);
}

static BOOL (*gOriginalInitBLControl)(id, SEL, long long) = nullptr;
static BOOL m2381InitBLControl(id selfObj, SEL cmd, long long mode) {
    return gOriginalInitBLControl(selfObj, cmd, mode == 3 ? 1 : mode);
}

static void m2381HookInitBLControl(void) {
    if (gBlInitModeHooked) return;
    Class bsi = objc_getClass("BrightnessSystemInternal");
    if (!bsi) return;
    Method method = class_getInstanceMethod(bsi, sel_registerName("initBLControl:"));
    char type[16] = "";
    if (method) method_getArgumentType(method, 2, type, sizeof(type));
    if (!method || method_getNumberOfArguments(method) != 3 || !type[0] || !strchr("qQlL", type[0])) return;
    gOriginalInitBLControl =
        reinterpret_cast<BOOL (*)(id, SEL, long long)>(method_setImplementation(method, reinterpret_cast<IMP>(m2381InitBLControl)));
    gBlInitModeHooked = 1;
}

static void m2381HookBrightnessProps(void) {
    static BOOL hooked = NO;
    if (hooked) return;
    m2381HookInitBLControl();
    Class bsi = objc_getClass("BrightnessSystemInternal");
    Class blc = objc_getClass("BLControl");
    Class cbd = objc_getClass("CBDisplayModuleiOS");
    if (!bsi && !blc) return;
    if (bsi) {
        SEL s3 = sel_registerName("setProperty:forKey:client:");
        Method m3 = class_getInstanceMethod(bsi, s3);
        if (m3 && method_getNumberOfArguments(m3) == 5) {
            __block BOOL (*orig)(id, SEL, id, id, id) =
                reinterpret_cast<BOOL (*)(id, SEL, id, id, id)>(method_getImplementation(m3));
            method_setImplementation(m3, imp_implementationWithBlock(^BOOL(id selfObj, id prop, id key, id client) {
                m2381ObserveBrightnessProp(key, prop);
                return orig(selfObj, s3, prop, key, client);
            }));
            ++gBlPropHooks;
        }
        SEL s2 = sel_registerName("setProperty:forKey:");
        Method m2 = class_getInstanceMethod(bsi, s2);
        if (m2 && method_getNumberOfArguments(m2) == 4) {
            __block BOOL (*orig)(id, SEL, id, id) =
                reinterpret_cast<BOOL (*)(id, SEL, id, id)>(method_getImplementation(m2));
            method_setImplementation(m2, imp_implementationWithBlock(^BOOL(id selfObj, id prop, id key) {
                m2381ObserveBrightnessProp(key, prop);
                return orig(selfObj, s2, prop, key);
            }));
            ++gBlPropHooks;
        }
        SEL c3 = sel_registerName("copyPropertyForKey:client:");
        Method mc3 = class_getInstanceMethod(bsi, c3);
        if (mc3 && method_getNumberOfArguments(mc3) == 4) {
            __block void *(*orig)(id, SEL, id, id) =
                reinterpret_cast<void *(*)(id, SEL, id, id)>(method_getImplementation(mc3));
            method_setImplementation(mc3, imp_implementationWithBlock(^void *(id selfObj, id key, id client) {
                id obj = (__bridge_transfer id)orig(selfObj, c3, key, client);
                id patched = m2381PatchBrightnessResult(key, obj);
                return (__bridge_retained void *)patched;
            }));
            ++gBlCopyHooks;
        }
        SEL c2 = sel_registerName("copyPropertyForKey:");
        Method mc2 = class_getInstanceMethod(bsi, c2);
        if (mc2 && method_getNumberOfArguments(mc2) == 3) {
            __block void *(*orig)(id, SEL, id) =
                reinterpret_cast<void *(*)(id, SEL, id)>(method_getImplementation(mc2));
            method_setImplementation(mc2, imp_implementationWithBlock(^void *(id selfObj, id key) {
                id obj = (__bridge_transfer id)orig(selfObj, c2, key);
                id patched = m2381PatchBrightnessResult(key, obj);
                return (__bridge_retained void *)patched;
            }));
            ++gBlCopyHooks;
        }
        m2381HookNotifyMethods(bsi);
    }
    if (blc) {
        if (!gBlPropHooks) {
            SEL sb = sel_registerName("setPropertyWithKey:property:client:");
            Method mb = class_getInstanceMethod(blc, sb);
            if (mb && method_getNumberOfArguments(mb) == 5) {
                __block BOOL (*orig)(id, SEL, id, id, id) =
                    reinterpret_cast<BOOL (*)(id, SEL, id, id, id)>(method_getImplementation(mb));
                method_setImplementation(mb, imp_implementationWithBlock(^BOOL(id selfObj, id key, id prop, id client) {
                    m2381ObserveBrightnessProp(key, prop);
                    return orig(selfObj, sb, key, prop, client);
                }));
                ++gBlPropHooks;
            }
        }
        SEL cb = sel_registerName("copyPropertyWithKey:client:");
        Method mcb = class_getInstanceMethod(blc, cb);
        if (mcb && method_getNumberOfArguments(mcb) == 4) {
            __block void *(*orig)(id, SEL, id, id) =
                reinterpret_cast<void *(*)(id, SEL, id, id)>(method_getImplementation(mcb));
            method_setImplementation(mcb, imp_implementationWithBlock(^void *(id selfObj, id key, id client) {
                id obj = (__bridge_transfer id)orig(selfObj, cb, key, client);
                id patched = m2381PatchBrightnessResult(key, obj);
                return (__bridge_retained void *)patched;
            }));
            ++gBlCopyHooks;
        }
        m2381HookNotifyMethods(blc);
    }
    if (cbd) {
        m2381HookNotifyMethods(cbd);
        SEL ssp = sel_registerName("setProperty:forKey:");
        Method msp = class_getInstanceMethod(cbd, ssp);
        if (msp && method_getNumberOfArguments(msp) == 4) {
            __block BOOL (*orig)(id, SEL, id, id) =
                reinterpret_cast<BOOL (*)(id, SEL, id, id)>(method_getImplementation(msp));
            method_setImplementation(msp, imp_implementationWithBlock(^BOOL(id selfObj, id prop, id key) {
                if ([key isKindOfClass:[NSString class]] &&
                    [(NSString *)key isEqualToString:@"DisplaySyncBrightnessTransactions"]) {
                    return orig(selfObj, ssp, @NO, key);
                }
                return orig(selfObj, ssp, prop, key);
            }));
            ++gBlCopyHooks;
        }
        SEL sinit = sel_registerName("initWithBacklight:andContext:");
        Method minit = class_getInstanceMethod(cbd, sinit);
        if (minit && method_getNumberOfArguments(minit) == 4) {
            char a2[16] = "", a3[16] = "";
            method_getArgumentType(minit, 2, a2, sizeof(a2));
            method_getArgumentType(minit, 3, a3, sizeof(a3));
            if ((a2[0] == 'I' || a2[0] == 'i') && a3[0] == '@') {
                __block id (*orig)(id, SEL, unsigned int, id) =
                    reinterpret_cast<id (*)(id, SEL, unsigned int, id)>(method_getImplementation(minit));
                method_setImplementation(minit, imp_implementationWithBlock(^id(id selfObj, unsigned int bl, id ctx) {
                    id ret = orig(selfObj, sinit, bl, ctx);
                    if (ret) {
                        ((BOOL (*)(id, SEL, id, id))objc_msgSend)(
                            ret, ssp, @NO, @"DisplaySyncBrightnessTransactions");
                    }
                    return ret;
                }));
                ++gBlCopyHooks;
            }
        }
        SEL sstart = sel_registerName("start");
        Method mstart = class_getInstanceMethod(cbd, sstart);
        if (mstart && method_getNumberOfArguments(mstart) == 2) {
            __block void (*orig)(id, SEL) =
                reinterpret_cast<void (*)(id, SEL)>(method_getImplementation(mstart));
            method_setImplementation(mstart, imp_implementationWithBlock(^void(id selfObj) {
                ((BOOL (*)(id, SEL, id, id))objc_msgSend)(
                    selfObj, ssp, @NO, @"DisplaySyncBrightnessTransactions");
                orig(selfObj, sstart);
            }));
            ++gBlCopyHooks;
        }
    }
    Class cbdisp = objc_getClass("CBDisplayModule");
    if (cbdisp) m2381HookNotifyMethods(cbdisp);
    Class cbm = objc_getClass("CBModule");
    if (cbm) m2381HookNotifyMethods(cbm);
    if (gBlPropHooks) {
        hooked = YES;
        m2381SendBacklightDiag([NSString stringWithFormat:@"hooks init=%d prop=%d copy=%d aod=%d",
                                gBlInitModeHooked, gBlPropHooks, gBlCopyHooks, gAodHooks]);
    }
}

static void m2381HookAod(void) {
    m2381HookBrightnessProps();
    static BOOL done = NO;
    if (done || !objc_getClass("CBAODState")) return;
    done = YES;
    m2381HookBoolGetterNo("CBAODState", "isAODSupported");
    m2381HookBoolGetterNo("CBAODModule", "aodEnabled");
    m2381SendBacklightDiag([NSString stringWithFormat:@"aod-hooked init=%d prop=%d copy=%d aod=%d",
                            gBlInitModeHooked, gBlPropHooks, gBlCopyHooks, gAodHooks]);
}

__attribute__((constructor, used))
static void m2381BrightnessBridgeInit(void) {
    const char *prog = getprogname();
    if (!prog || strcmp(prog, "backboardd") != 0) return;
    @autoreleasepool {
        dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_NOW);
        m2381HookAod();
        for (int i = 1; i <= 20; ++i) {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(i) * 250 * NSEC_PER_MSEC),
                           dispatch_get_main_queue(), ^{
                               m2381HookAod();
                           });
        }
    }
}

}  // namespace
