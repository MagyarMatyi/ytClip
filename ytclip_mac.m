/*
 * ytclip_mac.m - YouTube klip-letöltő macOS-re (Objective-C / Cocoa, a C nyelv kiterjesztése)
 *
 * A yt-dlp-t hívja meg a háttérben a --download-sections kapcsolóval.
 * Előfeltétel (Terminalban):   brew install yt-dlp ffmpeg
 *
 * Fordítás (Xcode Command Line Tools kell: xcode-select --install):
 *   clang -O2 -fobjc-arc -framework Cocoa -o ytclip ytclip_mac.m
 * Indítás:
 *   ./ytclip
 */
#import <Cocoa/Cocoa.h>

/* ---------- segédfüggvények ---------- */

/* Megkeres egy futtatható programot a szokásos helyeken (a Finderből indított
   appok nem látják a Homebrew PATH-ját, ezért kell külön keresni). */
static NSArray<NSString *> *searchDirs(void)
{
    NSString *exeDir = [[[NSBundle mainBundle] executablePath] stringByDeletingLastPathComponent];
    return @[ exeDir ?: @".",
              @"/opt/homebrew/bin",   /* Apple Silicon Homebrew */
              @"/usr/local/bin",      /* Intel Homebrew */
              [NSHomeDirectory() stringByAppendingPathComponent:@".local/bin"],
              @"/usr/bin", @"/bin" ];
}

static NSString *findTool(NSString *name)
{
    NSFileManager *fm = [NSFileManager defaultManager];
    for (NSString *dir in searchDirs()) {
        NSString *p = [dir stringByAppendingPathComponent:name];
        if ([fm isExecutableFileAtPath:p]) return p;
    }
    return nil;
}

/* Idő ellenőrzése: SS, SS.mmm, MM:SS, HH:MM:SS (üres is lehet) */
static BOOL validTime(NSString *t)
{
    if (t.length == 0) return YES;
    NSCharacterSet *ok = [NSCharacterSet characterSetWithCharactersInString:@"0123456789:."];
    if ([t rangeOfCharacterFromSet:ok.invertedSet].location != NSNotFound) return NO;
    return [[t componentsSeparatedByString:@":"] count] <= 3;
}

static NSString *trimmed(NSTextField *f)
{
    return [f.stringValue stringByTrimmingCharactersInSet:
            [NSCharacterSet whitespaceAndNewlineCharacterSet]];
}

static void alertBox(NSWindow *w, NSString *msg)
{
    NSAlert *a = [[NSAlert alloc] init];
    a.messageText = msg;
    a.alertStyle = NSAlertStyleWarning;
    [a beginSheetModalForWindow:w completionHandler:nil];
}

/* ---------- alkalmazás ---------- */

@interface AppDelegate : NSObject <NSApplicationDelegate>
@property (strong) NSWindow *window;
@property (strong) NSTextField *urlField, *startField, *endField, *folderField;
@property (strong) NSButton *goButton;
@property (strong) NSTextView *logView;
@property (strong) NSTask *task;
@end

@implementation AppDelegate

- (NSTextField *)addLabel:(NSString *)text x:(CGFloat)x top:(CGFloat)top w:(CGFloat)w
{
    NSView *c = self.window.contentView;
    NSTextField *l = [NSTextField labelWithString:text];
    l.frame = NSMakeRect(x, c.bounds.size.height - top - 18, w, 18);
    l.autoresizingMask = NSViewMinYMargin;
    [c addSubview:l];
    return l;
}

- (NSTextField *)addField:(CGFloat)x top:(CGFloat)top w:(CGFloat)w stretch:(BOOL)stretch
{
    NSView *c = self.window.contentView;
    NSTextField *f = [[NSTextField alloc] initWithFrame:
        NSMakeRect(x, c.bounds.size.height - top - 24, w, 24)];
    f.autoresizingMask = NSViewMinYMargin | (stretch ? NSViewWidthSizable : 0);
    [c addSubview:f];
    return f;
}

- (void)applicationDidFinishLaunching:(NSNotification *)n
{
    NSRect frame = NSMakeRect(0, 0, 640, 500);
    self.window = [[NSWindow alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"YouTube klip letöltő";
    self.window.minSize = NSMakeSize(520, 380);
    NSView *c = self.window.contentView;
    CGFloat H = c.bounds.size.height;

    [self addLabel:@"YouTube link:" x:16 top:14 w:200];
    self.urlField = [self addField:16 top:34 w:608 stretch:YES];

    [self addLabel:@"Kezdet (pl. 1:30):" x:16 top:72 w:150];
    self.startField = [self addField:16 top:92 w:140 stretch:NO];
    [self addLabel:@"Vég (pl. 2:45):" x:176 top:72 w:150];
    self.endField = [self addField:176 top:92 w:140 stretch:NO];
    [self addLabel:@"(üresen hagyva: az egész videó)" x:336 top:96 w:280];

    [self addLabel:@"Célmappa:" x:16 top:130 w:200];
    self.folderField = [self addField:16 top:150 w:510 stretch:YES];
    NSArray *dl = NSSearchPathForDirectoriesInDomains(NSDownloadsDirectory, NSUserDomainMask, YES);
    self.folderField.stringValue = dl.firstObject ?: NSHomeDirectory();

    NSButton *browse = [NSButton buttonWithTitle:@"Tallózás…" target:self action:@selector(browse:)];
    browse.frame = NSMakeRect(534, H - 150 - 26, 90, 28);
    browse.autoresizingMask = NSViewMinYMargin | NSViewMinXMargin;
    [c addSubview:browse];

    self.goButton = [NSButton buttonWithTitle:@"Letöltés" target:self action:@selector(go:)];
    self.goButton.frame = NSMakeRect(16, H - 190 - 32, 608, 32);
    self.goButton.bezelStyle = NSBezelStyleRounded;
    self.goButton.keyEquivalent = @"\r";
    self.goButton.autoresizingMask = NSViewMinYMargin | NSViewWidthSizable;
    [c addSubview:self.goButton];

    NSScrollView *sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 16, 608, H - 190 - 32 - 16 - 16)];
    sv.hasVerticalScroller = YES;
    sv.borderType = NSBezelBorder;
    sv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    NSTextView *tv = [[NSTextView alloc] initWithFrame:sv.bounds];
    tv.editable = NO;
    tv.verticallyResizable = YES;
    tv.autoresizingMask = NSViewWidthSizable;
    tv.textContainer.widthTracksTextView = YES;
    tv.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    sv.documentView = tv;
    self.logView = tv;
    [c addSubview:sv];

    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [self.window makeFirstResponder:self.urlField];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { return YES; }

- (void)appendLog:(NSString *)line
{
    NSDictionary *attrs = @{ NSFontAttributeName: self.logView.font,
                             NSForegroundColorAttributeName: [NSColor textColor] };
    NSAttributedString *s = [[NSAttributedString alloc]
        initWithString:[line stringByAppendingString:@"\n"] attributes:attrs];
    [self.logView.textStorage appendAttributedString:s];
    [self.logView scrollRangeToVisible:NSMakeRange(self.logView.string.length, 0)];
}

- (void)browse:(id)sender
{
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.canChooseDirectories = YES;
    p.canChooseFiles = NO;
    p.canCreateDirectories = YES;
    p.prompt = @"Kiválaszt";
    [p beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r) {
        if (r == NSModalResponseOK && p.URL) self.folderField.stringValue = p.URL.path;
    }];
}

- (void)go:(id)sender
{
    NSString *url = trimmed(self.urlField);
    NSString *st = trimmed(self.startField);
    NSString *en = trimmed(self.endField);
    NSString *folder = trimmed(self.folderField);

    if (![url hasPrefix:@"http://"] && ![url hasPrefix:@"https://"]) {
        alertBox(self.window, @"Adj meg egy érvényes linket (http:// vagy https://)."); return;
    }
    if (!validTime(st) || !validTime(en)) {
        alertBox(self.window, @"Az idő formátuma: SS, MM:SS vagy HH:MM:SS (pl. 1:23 vagy 00:01:23)."); return;
    }
    if (folder.length == 0) { alertBox(self.window, @"Válassz célmappát."); return; }

    NSString *ytdlp = findTool(@"yt-dlp");
    if (!ytdlp) {
        alertBox(self.window, @"Nem találom a yt-dlp-t. Telepítsd: brew install yt-dlp ffmpeg"); return;
    }
    if (!findTool(@"ffmpeg")) {
        alertBox(self.window, @"Nem találom az ffmpeg-et. Telepítsd: brew install ffmpeg"); return;
    }

    NSMutableArray *args = [NSMutableArray arrayWithObjects:
        @"--newline", @"--no-playlist", @"--no-colors",
        @"-f", @"bv*+ba/b", @"--merge-output-format", @"mp4", nil];
    if (st.length || en.length) {
        [args addObjectsFromArray:@[
            @"--download-sections",
            [NSString stringWithFormat:@"*%@-%@", st.length ? st : @"0", en.length ? en : @"inf"],
            @"--force-keyframes-at-cuts" ]];
    }
    [args addObjectsFromArray:@[ @"-P", folder, @"-o", @"%(title)s [%(id)s].%(ext)s", url ]];

    /* PATH kiegészítése, hogy a yt-dlp megtalálja az ffmpeg-et */
    NSMutableDictionary *env = [[[NSProcessInfo processInfo] environment] mutableCopy];
    NSString *path = [searchDirs() componentsJoinedByString:@":"];
    if (env[@"PATH"]) path = [path stringByAppendingFormat:@":%@", env[@"PATH"]];
    env[@"PATH"] = path;

    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:ytdlp];
    task.arguments = args;
    task.environment = env;
    NSPipe *pipe = [NSPipe pipe];
    task.standardOutput = pipe;
    task.standardError = pipe;
    task.standardInput = [NSFileHandle fileHandleWithNullDevice];

    self.logView.string = @"";
    [self appendLog:@"Letöltés indul..."];
    self.goButton.enabled = NO;

    /* kimenet olvasása soronként */
    __block NSMutableData *buf = [NSMutableData data];
    __weak AppDelegate *weakSelf = self;
    pipe.fileHandleForReading.readabilityHandler = ^(NSFileHandle *h) {
        NSData *d = [h availableData];
        AppDelegate *me = weakSelf;
        if (d.length == 0) {                       /* EOF: a folyamat befejezte */
            h.readabilityHandler = nil;
            if (buf.length) {
                NSString *s = [[NSString alloc] initWithData:buf encoding:NSUTF8StringEncoding];
                if (s) dispatch_async(dispatch_get_main_queue(), ^{ [me appendLog:s]; });
            }
            [task waitUntilExit];
            int status = task.terminationStatus;
            dispatch_async(dispatch_get_main_queue(), ^{
                me.goButton.enabled = YES;
                me.task = nil;
                [me appendLog:status == 0 ? @"=== Kész! ==="
                    : [NSString stringWithFormat:@"=== Hiba (kilépési kód: %d) ===", status]];
            });
            return;
        }
        [buf appendData:d];
        const char *bytes = buf.bytes;
        NSUInteger len = buf.length, start = 0;
        NSMutableArray<NSString *> *lines = [NSMutableArray array];
        for (NSUInteger i = 0; i < len; i++) {
            if (bytes[i] == '\n' || bytes[i] == '\r') {
                if (i > start) {
                    NSString *s = [[NSString alloc] initWithBytes:bytes + start length:i - start
                                                         encoding:NSUTF8StringEncoding];
                    if (s) [lines addObject:s];
                }
                start = i + 1;
            }
        }
        [buf replaceBytesInRange:NSMakeRange(0, start) withBytes:NULL length:0];
        if (lines.count) {
            dispatch_async(dispatch_get_main_queue(), ^{
                for (NSString *l in lines) [me appendLog:l];
            });
        }
    };

    NSError *err = nil;
    if (![task launchAndReturnError:&err]) {
        pipe.fileHandleForReading.readabilityHandler = nil;
        [self appendLog:[NSString stringWithFormat:@"HIBA: %@", err.localizedDescription]];
        self.goButton.enabled = YES;
        return;
    }
    self.task = task;
}

@end

/* ---------- main + menü (a Cmd+V / Cmd+C működéséhez kell az Edit menü) ---------- */

static NSMenu *buildMenu(void)
{
    NSMenu *bar = [[NSMenu alloc] init];

    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [bar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"Kilépés" action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;

    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    [bar addItem:editItem];
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"Szerkesztés"];
    [edit addItemWithTitle:@"Kivágás"        action:@selector(cut:)       keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Másolás"        action:@selector(copy:)      keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Beillesztés"    action:@selector(paste:)     keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Összes kijelölése" action:@selector(selectAll:) keyEquivalent:@"a"];
    editItem.submenu = edit;
    return bar;
}

int main(int argc, const char *argv[])
{
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        AppDelegate *delegate = [[AppDelegate alloc] init];
        app.delegate = delegate;
        app.mainMenu = buildMenu();
        [app activateIgnoringOtherApps:YES];
        [app run];
    }
    return 0;
}
