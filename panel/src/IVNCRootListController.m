/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The iVNC page of Settings. */
#import "IVNCRootListController.h"
#import "IVNCStrings.h"
#include "core.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/stat.h>

#define PREFS_PATH "/var/mobile/Library/Preferences/io.github.drwerke.ivnc.plist"
#define DATA_DIR "/var/mobile/Library/ivnc"
#define STATUS_PATH DATA_DIR "/status"
#define PASSWD_PATH DATA_DIR "/passwd"
#define TRIGGER_PATH DATA_DIR "/trigger"
#define SERVER_PATH "/usr/libexec/ivncd"
#define SOURCE_URL @"https://github.com/drwerke/ivnc"

enum { PASSWORD_TIMEOUT_MS = 10000 };
enum { ALERT_LAN = 1, ALERT_PORT, ALERT_INFO };

NSString *IVNCString(NSString *key)
{
    NSBundle *bundle = [NSBundle bundleForClass:[IVNCRootListController class]];
    return [bundle localizedStringForKey:key value:key table:nil];
}

/* ---- preferences ---- */

/* the dictionary of a property list, nil if it is not one */
static NSDictionary *dictionary_from(const void *bytes, size_t size)
{
    id list = nil;
    @try {
        list = [NSPropertyListSerialization
            propertyListWithData:[NSData dataWithBytes:bytes length:size]
                         options:NSPropertyListImmutable format:NULL error:NULL];
    } @catch (NSException *e) {
        list = nil;
    }
    return [list isKindOfClass:[NSDictionary class]] ? list : nil;
}

static NSDictionary *read_prefs_file(void)
{
    static char buffer[65536];
    long size = ivnc_read_file(PREFS_PATH, buffer, sizeof buffer);
    return size > 0 ? dictionary_from(buffer, (size_t)size) : nil;
}

static struct ivnc_prefs load_prefs(void)
{
    NSDictionary *list = read_prefs_file();
    if (!list)
        return ivnc_prefs_defaults();

    struct ivnc_value values[IVNC_KEYS];
    memset(values, 0, sizeof values);
    for (int i = 0; i < IVNC_KEYS; i++) {
        id value = [list objectForKey:[NSString stringWithUTF8String:ivnc_key_names[i]]];
        if (!value)
            continue;
        values[i].kind = IVNC_OTHER;
        if ([value isKindOfClass:[NSNumber class]]) {
            BOOL boolean = CFGetTypeID((__bridge CFTypeRef)value) == CFBooleanGetTypeID();
            values[i].kind = boolean ? IVNC_BOOL : IVNC_NUMBER;
            values[i].number = [value doubleValue];
        } else if ([value isKindOfClass:[NSString class]]) {
            values[i].kind = IVNC_STRING;
            values[i].string = [value UTF8String];
        }
    }
    return ivnc_prefs_from_values(values);
}

static void post_changed(void)
{
    CFNotificationCenterPostNotification(CFNotificationCenterGetDarwinNotifyCenter(),
                                         CFSTR(IVNC_NOTIFY_CHANGED), NULL, NULL, true);
}

/* writes the file, pokes launchd and tells a running server */
static BOOL save_prefs(const struct ivnc_prefs *prefs)
{
    char xml[2048];
    size_t size = ivnc_prefs_xml(prefs, xml, sizeof xml);
    if (!size)
        return NO;
    /* keys the panel does not know stay in the file; "Scale" goes when the size
     * is automatic */
    NSDictionary *ours = dictionary_from(xml, size), *old = read_prefs_file();
    NSData *merged = nil;
    if (ours && old) {
        NSMutableDictionary *all = [old mutableCopy];
        if (prefs->half < 0)
            [all removeObjectForKey:@"Scale"];
        [all addEntriesFromDictionary:ours];
        merged = [NSPropertyListSerialization dataWithPropertyList:all
            format:NSPropertyListXMLFormat_v1_0 options:0 error:NULL];
        if (!merged)
            return NO;
    }
    if (!ivnc_write_atomic(PREFS_PATH, merged ? merged.bytes : xml,
                           merged ? merged.length : size, 0644))
        return NO;
    mkdir(DATA_DIR, 0700);
    ivnc_touch_in_place(TRIGGER_PATH, 0644);
    post_changed();
    return YES;
}

/* the IPv4 address of the Wi-Fi interface, nil without one; never stored */
static NSString *wifi_address(void)
{
    struct ifaddrs *all = NULL;
    NSString *address = nil;
    if (getifaddrs(&all))
        return nil;
    for (struct ifaddrs *i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) ||
            strcmp(i->ifa_name, "en0"))
            continue;
        char text[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr,
                      text, sizeof text))
            address = [NSString stringWithUTF8String:text];
        break;
    }
    freeifaddrs(all);
    return address;
}

static void status_changed(CFNotificationCenterRef center, void *observer, CFStringRef name,
                           const void *object, CFDictionaryRef info)
{
    [(__bridge IVNCRootListController *)observer reloadSpecifiers];
}

@implementation IVNCRootListController {
    __weak IVNCPasswordController *_sheet;
    UIAlertView *_alert;
    BOOL _saving;           /* ivncd passwd is running */
    BOOL _enableAfterSave;  /* the switch was waiting for a password */
    BOOL _observing;
    NSTimer *_timer;        /* only while the page is visible: it retains us */
    NSString *_shownStatus; /* what the rows were built from */
}

/* ---- life cycle ---- */

- (void)viewDidLoad
{
    [super viewDidLoad];
    if (_observing)
        return;
    _observing = YES;
    CFNotificationCenterAddObserver(CFNotificationCenterGetDarwinNotifyCenter(),
                                    (__bridge const void *)self, status_changed,
                                    CFSTR(IVNC_NOTIFY_STATUS), NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(reloadSpecifiers)
        name:UIApplicationDidBecomeActiveNotification object:nil];
}

- (void)dealloc
{
    if (_observing) {
        CFNotificationCenterRemoveObserver(CFNotificationCenterGetDarwinNotifyCenter(),
                                           (__bridge const void *)self,
                                           CFSTR(IVNC_NOTIFY_STATUS), NULL);
        [[NSNotificationCenter defaultCenter] removeObserver:self];
    }
    _alert.delegate = nil;
}

- (void)viewWillAppear:(BOOL)animated
{
    [super viewWillAppear:animated];
    [self reloadSpecifiers];   /* status and address may have changed */
}

- (void)viewDidAppear:(BOOL)animated
{
    [super viewDidAppear:animated];
    [_timer invalidate];
    _timer = [NSTimer scheduledTimerWithTimeInterval:2 target:self
                                            selector:@selector(checkStatus) userInfo:nil
                                             repeats:YES];
    [self checkStatus];
}

- (void)viewWillDisappear:(BOOL)animated
{
    [_timer invalidate];
    _timer = nil;
    [super viewWillDisappear:animated];
}

/* a server that dies cannot say so: look, and redraw only on a change */
- (void)checkStatus
{
    struct ivnc_prefs prefs = load_prefs();
    struct ivnc_status status = [self status:&prefs];
    if (![[self describe:&status] isEqualToString:_shownStatus])
        [self reloadSpecifiers];
}

- (NSString *)describe:(const struct ivnc_status *)status
{
    return [NSString stringWithFormat:@"%d %d %d %s", status->state, status->codec,
                                      status->stopped, status->message];
}

/* ---- rows ---- */

- (PSSpecifier *)row:(NSString *)identifier title:(NSString *)title cell:(NSInteger)cell
                 set:(SEL)set get:(SEL)get
{
    /* iOS disables a link without a destination; the taps are handled in
     * didSelectRowAtIndexPath, this class is never opened */
    BOOL link = cell == PSLinkCell || cell == PSLinkListCell;
    PSSpecifier *row = [PSSpecifier preferenceSpecifierNamed:title target:self set:set get:get
        detail:link ? [PSListItemsController class] : Nil cell:cell edit:Nil];
    [row setProperty:identifier forKey:@"id"];
    return row;
}

- (PSSpecifier *)group:(NSString *)title footer:(NSString *)footer
{
    PSSpecifier *group = [PSSpecifier preferenceSpecifierNamed:title target:self set:NULL
                                                           get:NULL detail:Nil cell:PSGroupCell
                                                          edit:Nil];
    if (footer)
        [group setProperty:footer forKey:@"footerText"];
    return group;
}

- (NSArray *)buildSpecifiers
{
    struct ivnc_prefs prefs = load_prefs();
    struct ivnc_status status = [self status:&prefs];
    _shownStatus = [self describe:&status];
    NSString *wifi = wifi_address();
    NSMutableArray *rows = [NSMutableArray array];

    [rows addObject:[self group:nil footer:nil]];
    [rows addObject:[self row:@"enabled" title:@"iVNC" cell:PSSwitchCell
                          set:@selector(setEnabled:specifier:) get:@selector(enabled:)]];

    NSString *footer = nil;
    if (status.state == IVNC_ERROR)
        footer = status.stopped ? IVNCString(@"SERVER_STOPPED")
            : status.message[0]
            ? [NSString stringWithFormat:IVNCString(@"ERROR_CODE"), @(status.message)]
            : IVNCString(@"ERROR_UNKNOWN");
    [rows addObject:[self group:nil footer:footer]];
    [rows addObject:[self row:@"status" title:IVNCString(@"STATUS") cell:PSTitleValueCell
                          set:NULL get:@selector(value:)]];
    [rows addObject:[self row:@"address" title:IVNCString(@"ADDRESS") cell:PSTitleValueCell
                          set:NULL get:@selector(value:)]];

    BOOL password = ivnc_file_present(PASSWD_PATH);
    [rows addObject:[self group:nil footer:IVNCString(@"PASSWORD_HINT")]];
    [rows addObject:[self row:@"password"
                        title:IVNCString(password ? @"PASSWORD_CHANGE" : @"PASSWORD_SET")
                         cell:PSLinkCell set:NULL get:NULL]];

    [rows addObject:[self group:IVNCString(@"ACCESS")
                         footer:IVNCString(prefs.lan ? @"ACCESS_LAN_HINT" : @"ACCESS_SSH_HINT")]];
    [rows addObject:[self row:@"access-ssh" title:IVNCString(@"ACCESS_SSH") cell:PSButtonCell
                          set:NULL get:NULL]];
    [rows addObject:[self row:@"access-lan" title:IVNCString(@"ACCESS_LAN") cell:PSButtonCell
                          set:NULL get:NULL]];

    [rows addObject:[self group:IVNCString(@"QUALITY") footer:nil]];
    PSSpecifier *quality = [self row:@"quality" title:IVNCString(@"QUALITY") cell:PSSegmentCell
                                 set:@selector(setValue:specifier:) get:@selector(value:)];
    [quality setValues:@[@"fast", @"balanced", @"sharp"]
                titles:@[IVNCString(@"QUALITY_FAST"), IVNCString(@"QUALITY_BALANCED"),
                         IVNCString(@"QUALITY_SHARP")]];
    [rows addObject:quality];
    PSSpecifier *network = [PSSpecifier preferenceSpecifierNamed:IVNCString(@"NETWORK") target:self
        set:@selector(setValue:specifier:) get:@selector(value:)
        detail:[PSListItemsController class] cell:PSLinkListCell edit:Nil];
    [network setProperty:@"network" forKey:@"id"];
    [network setValues:@[@"auto", @"fast", @"slow"]
                titles:@[IVNCString(@"NETWORK_AUTO"), IVNCString(@"NETWORK_FAST"),
                         IVNCString(@"NETWORK_SLOW")]];
    [rows addObject:network];

    [rows addObject:[self group:nil footer:IVNCString(@"HARDWARE_HINT")]];
    [rows addObject:[self row:@"hardware" title:IVNCString(@"HARDWARE_VIDEO") cell:PSSwitchCell
                          set:@selector(setValue:specifier:) get:@selector(value:)]];

    [rows addObject:[self group:IVNCString(@"SIZE") footer:nil]];
    PSSpecifier *size = [self row:@"size" title:IVNCString(@"SIZE") cell:PSSegmentCell
                              set:@selector(setValue:specifier:) get:@selector(value:)];
    [size setValues:@[@0, @1, @0.5] titles:@[IVNCString(@"SIZE_AUTO"), IVNCString(@"SIZE_FULL"),
                                             IVNCString(@"SIZE_HALF")]];
    [rows addObject:size];

    [rows addObject:[self group:nil footer:nil]];
    PSSpecifier *fps = [PSSpecifier preferenceSpecifierNamed:IVNCString(@"FPS") target:self
        set:@selector(setValue:specifier:) get:@selector(value:)
        detail:[PSListItemsController class] cell:PSLinkListCell edit:Nil];
    [fps setProperty:@"fps" forKey:@"id"];
    NSMutableArray *numbers = [NSMutableArray array], *titles = [NSMutableArray array];
    for (int i = 1; i <= IVNC_FPS_MAX; i++) {
        [numbers addObject:@(i)];
        [titles addObject:[NSString stringWithFormat:@"%d", i]];
    }
    [fps setValues:numbers titles:titles];
    [rows addObject:fps];
    [rows addObject:[self row:@"viewonly" title:IVNCString(@"VIEW_ONLY") cell:PSSwitchCell
                          set:@selector(setValue:specifier:) get:@selector(value:)]];
    PSSpecifier *port = [self row:@"port" title:IVNCString(@"PORT") cell:PSLinkListCell
                              set:NULL get:@selector(value:)];
    [port setValues:@[@(prefs.port)] titles:@[[NSString stringWithFormat:@"%d", prefs.port]]];
    [rows addObject:port];

    NSString *help = [NSString stringWithFormat:IVNCString(prefs.lan ? @"HELP_LAN" : @"HELP_SSH"),
                      wifi ? wifi : IVNCString(@"NO_WIFI_PLACEHOLDER"), prefs.port];
    [rows addObject:[self group:IVNCString(@"HELP") footer:help]];

    [rows addObject:[self group:nil footer:nil]];
    [rows addObject:[self row:@"licenses" title:IVNCString(@"LICENSES") cell:PSLinkCell
                          set:NULL get:NULL]];
    [rows addObject:[self row:@"source" title:IVNCString(@"SOURCE") cell:PSLinkCell
                          set:NULL get:NULL]];
    [rows addObject:[self row:@"version" title:IVNCString(@"VERSION") cell:PSTitleValueCell
                          set:NULL get:@selector(value:)]];
    return rows;
}

- (NSArray *)specifiers
{
    if (!_specifiers) {
        @try {
            _specifiers = [self buildSpecifiers];
        } @catch (NSException *e) {
            NSLog(@"iVNC settings: %@", e.name);
            _specifiers = @[];
        }
        self.title = @"iVNC";
    }
    return _specifiers;
}

/* ---- values ---- */

/* what the server reports; a disabled server is off whatever the file says */
- (struct ivnc_status)status:(const struct ivnc_prefs *)prefs
{
    char text[512];
    if (!prefs->enabled || ivnc_read_file(STATUS_PATH, text, sizeof text) < 0)
        return ivnc_status_parse("");
    struct ivnc_status status = ivnc_status_parse(text);
    ivnc_status_check(&status, prefs->enabled);
    return status;
}

- (id)enabled:(PSSpecifier *)row
{
    return @((BOOL)(load_prefs().enabled != 0));
}

- (id)value:(PSSpecifier *)row
{
    struct ivnc_prefs prefs = load_prefs();
    NSString *key = [row propertyForKey:@"id"];
    if ([key isEqualToString:@"status"]) {
        static NSString *const names[] = {
            @"STATE_OFF", @"STATE_LISTENING", @"STATE_CONNECTED", @"STATE_ERROR"
        };
        struct ivnc_status status = [self status:&prefs];
        if (status.state == IVNC_CONNECTED && status.codec == IVNC_CODEC_H264)
            return IVNCString(@"STATE_HARDWARE");
        if (status.state == IVNC_CONNECTED && status.codec == IVNC_CODEC_SOFTWARE)
            return IVNCString(@"STATE_SOFTWARE");
        return IVNCString(names[status.state]);
    }
    if ([key isEqualToString:@"address"]) {
        if (!prefs.lan)
            return @"127.0.0.1:5901";   /* the computer's end of the tunnel */
        NSString *wifi = wifi_address();
        return wifi ? [NSString stringWithFormat:@"%@:%d", wifi, prefs.port]
                    : IVNCString(@"NO_WIFI");
    }
    if ([key isEqualToString:@"quality"])
        return @(ivnc_quality_name(prefs.quality));
    if ([key isEqualToString:@"network"])
        return @(ivnc_network_name(prefs.network));
    if ([key isEqualToString:@"size"])
        return prefs.half < 0 ? @0 : prefs.half ? @0.5 : @1;
    if ([key isEqualToString:@"fps"])
        return @(prefs.fps);
    if ([key isEqualToString:@"viewonly"])
        return @((BOOL)(prefs.view_only != 0));
    if ([key isEqualToString:@"port"])
        return @(prefs.port);
    if ([key isEqualToString:@"hardware"])
        return @((BOOL)(prefs.hardware != 0));
    if ([key isEqualToString:@"version"]) {
        NSBundle *bundle = [NSBundle bundleForClass:[self class]];
        return [bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    }
    return @"";
}

- (void)store:(const struct ivnc_prefs *)prefs
{
    if (!save_prefs(prefs))
        [self alert:IVNCString(@"SAVE_FAILED")];
}

- (void)setValue:(id)value specifier:(PSSpecifier *)row
{
    struct ivnc_prefs prefs = load_prefs();
    NSString *key = [row propertyForKey:@"id"];
    if ([key isEqualToString:@"quality"] && [value isKindOfClass:[NSString class]]) {
        for (int q = IVNC_FAST; q <= IVNC_SHARP; q++)
            if ([value isEqualToString:@(ivnc_quality_name((enum ivnc_quality)q))])
                prefs.quality = (enum ivnc_quality)q;
    } else if ([key isEqualToString:@"network"] && [value isKindOfClass:[NSString class]]) {
        for (int n = IVNC_NET_AUTO; n <= IVNC_NET_SLOW; n++)
            if ([value isEqualToString:@(ivnc_network_name((enum ivnc_network)n))])
                prefs.network = (enum ivnc_network)n;
    } else if (![value isKindOfClass:[NSNumber class]]) {
        return;
    } else if ([key isEqualToString:@"size"]) {
        double scale = [value doubleValue];
        prefs.half = scale == 0.5 ? 1 : scale == 1 ? 0 : -1;
    } else if ([key isEqualToString:@"fps"]) {
        int fps = [value intValue];
        if (fps >= 1 && fps <= IVNC_FPS_MAX)
            prefs.fps = fps;
    } else if ([key isEqualToString:@"viewonly"]) {
        prefs.view_only = [value boolValue];
    } else if ([key isEqualToString:@"hardware"]) {
        prefs.hardware = [value boolValue];
    }
    [self store:&prefs];
}

- (void)setEnabled:(id)value specifier:(PSSpecifier *)row
{
    struct ivnc_prefs prefs = load_prefs();
    prefs.enabled = [value respondsToSelector:@selector(boolValue)] && [value boolValue];
    if (prefs.enabled && !ivnc_file_present(PASSWD_PATH)) {
        [self reloadSpecifiers];   /* the switch stays off */
        [self askPassword:YES];
        return;
    }
    [self store:&prefs];
    [self reloadSpecifiers];
}

/* ---- taps ---- */

- (UITableViewCell *)tableView:(UITableView *)table cellForRowAtIndexPath:(NSIndexPath *)path
{
    UITableViewCell *cell = [super tableView:table cellForRowAtIndexPath:path];
    if (![cell respondsToSelector:@selector(specifier)])
        return cell;
    NSString *key = [[cell specifier] propertyForKey:@"id"];
    BOOL ssh = [key isEqualToString:@"access-ssh"];
    if (ssh || [key isEqualToString:@"access-lan"]) {
        BOOL chosen = ssh == !load_prefs().lan;
        cell.accessoryType = chosen ? UITableViewCellAccessoryCheckmark
                                    : UITableViewCellAccessoryNone;
        cell.accessibilityTraits = UIAccessibilityTraitButton |
            (chosen ? UIAccessibilityTraitSelected : UIAccessibilityTraitNone);
    }
    return cell;
}

- (void)tableView:(UITableView *)table didSelectRowAtIndexPath:(NSIndexPath *)path
{
    UITableViewCell *cell = [table cellForRowAtIndexPath:path];
    NSString *key = [cell respondsToSelector:@selector(specifier)]
        ? [[cell specifier] propertyForKey:@"id"] : nil;
    if ([key isEqualToString:@"password"]) {
        [self askPassword:NO];
    } else if ([key isEqualToString:@"access-ssh"]) {
        [self setLAN:NO];
    } else if ([key isEqualToString:@"access-lan"]) {
        if (!load_prefs().lan)
            [self confirmLAN];
    } else if ([key isEqualToString:@"port"]) {
        [self askPort];
    } else if ([key isEqualToString:@"licenses"]) {
        [self showLicenses];
    } else if ([key isEqualToString:@"source"]) {
        [[UIApplication sharedApplication] openURL:[NSURL URLWithString:SOURCE_URL]];
    } else {
        [super tableView:table didSelectRowAtIndexPath:path];
        return;
    }
    [table deselectRowAtIndexPath:path animated:YES];
}

- (void)setLAN:(BOOL)lan
{
    struct ivnc_prefs prefs = load_prefs();
    prefs.lan = lan;
    [self store:&prefs];
    [self reloadSpecifiers];
}

/* ---- alerts ---- */

- (void)present:(UIAlertView *)alert
{
    _alert.delegate = nil;
    [_alert dismissWithClickedButtonIndex:_alert.cancelButtonIndex animated:NO];
    _alert = alert;
    [alert show];
}

- (void)alert:(NSString *)message
{
    UIAlertView *alert = [[UIAlertView alloc] initWithTitle:@"iVNC" message:message delegate:self
                                          cancelButtonTitle:IVNCString(@"OK")
                                          otherButtonTitles:nil];
    alert.tag = ALERT_INFO;
    [self present:alert];
}

- (void)confirmLAN
{
    UIAlertView *alert = [[UIAlertView alloc] initWithTitle:IVNCString(@"ACCESS_LAN")
        message:IVNCString(@"LAN_WARNING") delegate:self
        cancelButtonTitle:IVNCString(@"CANCEL") otherButtonTitles:IVNCString(@"ALLOW"), nil];
    alert.tag = ALERT_LAN;
    [self present:alert];
}

- (void)askPort
{
    UIAlertView *alert = [[UIAlertView alloc] initWithTitle:IVNCString(@"PORT")
        message:IVNCString(@"PORT_HINT") delegate:self
        cancelButtonTitle:IVNCString(@"CANCEL") otherButtonTitles:IVNCString(@"OK"), nil];
    alert.alertViewStyle = UIAlertViewStylePlainTextInput;
    UITextField *field = [alert textFieldAtIndex:0];
    field.keyboardType = UIKeyboardTypeNumberPad;
    field.text = [NSString stringWithFormat:@"%d", load_prefs().port];
    field.accessibilityLabel = IVNCString(@"PORT");
    alert.tag = ALERT_PORT;
    [self present:alert];
}

- (void)alertView:(UIAlertView *)alert clickedButtonAtIndex:(NSInteger)button
{
    if (alert != _alert)
        return;
    alert.delegate = nil;
    _alert = nil;
    if (button == alert.cancelButtonIndex)
        return;
    if (alert.tag == ALERT_LAN) {
        [self setLAN:YES];
    } else if (alert.tag == ALERT_PORT) {
        int port = ivnc_parse_port([[alert textFieldAtIndex:0].text UTF8String]);
        if (!port) {
            /* after this alert has gone */
            [self performSelector:@selector(alert:) withObject:IVNCString(@"PORT_INVALID")
                       afterDelay:0.4];
            return;
        }
        struct ivnc_prefs prefs = load_prefs();
        prefs.port = port;
        [self store:&prefs];
        [self reloadSpecifiers];
    }
}

/* ---- password ---- */

- (void)askPassword:(BOOL)enable
{
    if (self.presentedViewController)
        return;
    if (_saving) {
        [self alert:IVNCString(@"PASSWORD_SAVING")];
        return;
    }
    _enableAfterSave = enable;
    IVNCPasswordController *sheet = [[IVNCPasswordController alloc] init];
    sheet.delegate = self;
    _sheet = sheet;
    UINavigationController *navigation =
        [[UINavigationController alloc] initWithRootViewController:sheet];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)passwordSheetCancelled:(IVNCPasswordController *)sheet
{
    _enableAfterSave = NO;   /* a save already running still completes */
    _sheet = nil;
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)passwordSheet:(IVNCPasswordController *)sheet save:(NSString *)password
{
    if (_saving) {
        [sheet finishWithError:IVNCString(@"PASSWORD_FAILED")];
        return;
    }
    _saving = YES;
    mkdir(DATA_DIR, 0700);
    /* The controller is kept by hand so that its last release cannot happen on
     * the background queue. */
    CFTypeRef keep = CFBridgingRetain(self);
    NSString *secret = [password copy];
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        enum ivnc_pwresult result =
            ivnc_set_password(SERVER_PATH, [secret UTF8String], PASSWORD_TIMEOUT_MS);
        dispatch_async(dispatch_get_main_queue(), ^{
            IVNCRootListController *controller = CFBridgingRelease(keep);
            [controller passwordSaved:result];
        });
    });
}

- (void)passwordSaved:(enum ivnc_pwresult)result
{
    _saving = NO;
    NSString *error = nil;
    switch (result) {
    case IVNC_SAVED: break;
    case IVNC_REJECT_SHORT: error = @"PASSWORD_SHORT"; break;
    case IVNC_REJECT_CHARS: error = @"PASSWORD_CHARS"; break;
    case IVNC_MISSING: error = @"SERVER_MISSING"; break;
    case IVNC_TIMEOUT: error = @"SERVER_TIMEOUT"; break;
    case IVNC_FAILED: error = @"PASSWORD_FAILED"; break;
    }
    if (!error) {
        struct ivnc_prefs prefs = load_prefs();
        if (_enableAfterSave)
            prefs.enabled = 1;
        _enableAfterSave = NO;
        [self store:&prefs];   /* also makes the server read the new password */
        [self reloadSpecifiers];
    }
    if (error && !_sheet)
        [self alert:IVNCString(error)];   /* the sheet was closed meanwhile */
    else
        [_sheet finishWithError:error ? IVNCString(error) : nil];
}

/* ---- licenses ---- */

- (void)showLicenses
{
    if (self.presentedViewController)
        return;
    NSBundle *bundle = [NSBundle bundleForClass:[self class]];
    NSString *path = [bundle pathForResource:@"LICENSE" ofType:@"txt"];
    NSString *license = path ? [NSString stringWithContentsOfFile:path
        encoding:NSUTF8StringEncoding error:NULL] : nil;

    UIViewController *page = [[UIViewController alloc] init];
    page.title = IVNCString(@"LICENSES");
    UITextView *text = [[UITextView alloc] initWithFrame:CGRectZero];
    text.editable = NO;
    text.font = [UIFont systemFontOfSize:13];
    text.text = [NSString stringWithFormat:@"%@\n\n%@", IVNCString(@"LEGAL"),
                 license ? license : @"GPL-3.0-or-later"];
    page.view = text;
    page.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self
        action:@selector(closeModal)];
    UINavigationController *navigation =
        [[UINavigationController alloc] initWithRootViewController:page];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)closeModal
{
    [self dismissViewControllerAnimated:YES completion:nil];
}

@end
