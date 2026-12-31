// SPDX-License-Identifier: GPL-3.0-or-later
// Status-only guest client. Follows the SystemStatus domain used by iDroid's
// guest/cellular, with the selectors provided by 24B156. SpringBoard owns
// layout, contrast and animation. No access to radio controls or identifiers.
typedef unsigned long Size;
typedef _Bool Bool;
extern int sysctlbyname(const char *, void *, Size *, void *, Size);
extern void *dlopen(const char *, int);
extern unsigned sleep(unsigned);
extern Class objc_getClass(const char *);

__attribute__((objc_root_class))
@interface NSObject
+ (instancetype)new;
+ (Bool)respondsToSelector:(SEL)selector;
- (Bool)respondsToSelector:(SEL)selector;
@end
@interface NSString : NSObject
+ (instancetype)stringWithUTF8String:(const char *)string;
@end
@interface STStatusBarDataWifiEntry : NSObject
+ (instancetype)entryWithType:(long long)type
                       status:(long long)status
                  lowDataMode:(Bool)lowDataMode
                     rawValue:(long long)rawValue
                 displayValue:(long long)displayValue
              displayRawValue:(Bool)displayRawValue;
@end
@interface STStatusBarDataCellularEntry : NSObject
+ (instancetype)entryWithType:(long long)type
                  stringValue:(NSString *)string
         crossfadeStringValue:(NSString *)crossfadeString
             badgeStringValue:(NSString *)badgeString
                  wifiCalling:(Bool)wifiCalling
               callForwarding:(Bool)callForwarding
         showsSOSWhenDisabled:(Bool)showsSOSWhenDisabled
                 sosAvailable:(Bool)sosAvailable
          isBootstrapCellular:(Bool)isBootstrapCellular
                       status:(long long)status
                  lowDataMode:(Bool)lowDataMode
                     rawValue:(long long)rawValue
                 displayValue:(long long)displayValue
              displayRawValue:(Bool)displayRawValue;
@end
@interface STMutableStatusBarOverridesStatusDomainData : NSObject
- (void)setEntry:(id)entry forKey:(NSString *)key;
@end
@interface STStatusBarOverridesStatusDomainPublisher : NSObject
- (void)setData:(STMutableStatusBarOverridesStatusDomainData *)data;
@end

static NSString *text(const char *value)
{
    return [NSString stringWithUTF8String:value];
}

static STStatusBarDataCellularEntry *cellular(unsigned info)
{
    Class cls = objc_getClass("STStatusBarDataCellularEntry");
    if (!info || ![cls respondsToSelector:@selector(entryWithType:stringValue:crossfadeStringValue:badgeStringValue:wifiCalling:callForwarding:showsSOSWhenDisabled:sosAvailable:isBootstrapCellular:status:lowDataMode:rawValue:displayValue:displayRawValue:)])
        return (id)0;
    return [cls entryWithType:(info >> 3) stringValue:text("") crossfadeStringValue:(id)0 badgeStringValue:(id)0
                 wifiCalling:0 callForwarding:0 showsSOSWhenDisabled:0 sosAvailable:0 isBootstrapCellular:0
                 status:5 lowDataMode:0 rawValue:0 displayValue:(info & 7) displayRawValue:0];
}

static STStatusBarDataWifiEntry *wireless(unsigned info)
{
    Class cls = objc_getClass("STStatusBarDataWifiEntry");
    if (!info || ![cls respondsToSelector:@selector(entryWithType:status:lowDataMode:rawValue:displayValue:displayRawValue:)])
        return (id)0;
    // Type 0 is regular Wi-Fi. Status 5 means connected.
    return [cls entryWithType:0 status:5 lowDataMode:0 rawValue:-(int)(info >> 2)
                 displayValue:(info & 3) displayRawValue:0];
}

int main(void)
{
    STStatusBarOverridesStatusDomainPublisher *publisher = (id)0;
    int last = 0;
    for (;;) {
        // Wait for the desktop before opening SystemStatus. A new data
        // object releases the previous overrides on disconnect or SIM loss.
        int signal = -1;
        Size bytes = sizeof(signal);
        if (sysctlbyname("net.orchard.status", &signal, &bytes, 0, 0) || bytes != sizeof(signal))
            return 1;
        if (signal >= 0 && signal != last) {
            @autoreleasepool {
                if (!publisher) {
                    if (!dlopen("/System/Library/PrivateFrameworks/SystemStatus.framework/SystemStatus", 2))
                        return 2;
                    publisher = [objc_getClass("STStatusBarOverridesStatusDomainPublisher") new];
                    if (![publisher respondsToSelector:@selector(setData:)]) return 3;
                }
                STMutableStatusBarOverridesStatusDomainData *data =
                    [objc_getClass("STMutableStatusBarOverridesStatusDomainData") new];
                if (![data respondsToSelector:@selector(setEntry:forKey:)]) return 4;
                [data setEntry:wireless(signal & 511) forKey:text("wifiEntry")];
                [data setEntry:cellular((signal >> 9) & 127) forKey:text("cellularEntry")];
                [data setEntry:cellular((signal >> 16) & 127) forKey:text("secondaryCellularEntry")];
                [publisher setData:data];
                last = signal;
            }
        }
        sleep(2);
    }
}
