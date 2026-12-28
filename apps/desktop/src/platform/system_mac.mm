// macOS: starting with the session is a launch agent of the user's, a property list in
// ~/Library/LaunchAgents that the system reads when the user signs in. It needs no signature and
// no permission, and the user sees it, and can turn it off, in System Settings > General >
// Login Items.
#include "system.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

#include <unistd.h>

#import <AppKit/AppKit.h>
#import <objc/message.h>

namespace utts::reader {

namespace {

QString entry_path(const QString & entry) {
    return QDir::home().filePath(QStringLiteral("Library/LaunchAgents/") + entry + QStringLiteral(".plist"));
}

// Whether the user turned the agent off in the system's settings, which the system keeps on its
// own and not in the file.
bool turned_off(const QString & entry) {
    QProcess launchctl;
    launchctl.start(QStringLiteral("/bin/launchctl"), {QStringLiteral("print-disabled"), QStringLiteral("gui/%1").arg(getuid())});
    if (!launchctl.waitForFinished(5000)) {
        launchctl.kill();
        launchctl.waitForFinished(1000);
        return false;
    }
    // One line for each agent that was ever turned on or off: "name" => disabled (or => true,
    // as older systems say it).
    const QString wanted = QLatin1Char('"') + entry + QStringLiteral("\" => ");
    for (const QString & line : QString::fromUtf8(launchctl.readAllStandardOutput()).split(QLatin1Char('\n'))) {
        const qsizetype at = line.indexOf(wanted);
        if (at < 0) continue;
        const QString value = line.mid(at + wanted.size()).trimmed();
        return value.startsWith(QLatin1String("disabled")) || value.startsWith(QLatin1String("true"));
    }
    return false;
}

}  // namespace

QString autostartCommand() {
    return QStringLiteral("\"") + QCoreApplication::applicationFilePath() + QStringLiteral("\" --minimized");
}

bool autostartEnabled(const QString & entry) {
    @autoreleasepool {
        NSDictionary * const agent = [NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:entry_path(entry).toNSString()] error:nil];
        if (!agent) return false;
        NSArray * const arguments = agent[@"ProgramArguments"];
        if (![arguments isKindOfClass:NSArray.class] || arguments.count != 2) return false;
        if (![arguments[0] isKindOfClass:NSString.class] || ![arguments[1] isKindOfClass:NSString.class]) return false;
        if (QString::fromNSString(arguments[0]) != QCoreApplication::applicationFilePath()) return false;
        if (![arguments[1] isEqualToString:@"--minimized"]) return false;
        NSNumber * const disabled = agent[@"Disabled"];
        if ([disabled isKindOfClass:NSNumber.class] && disabled.boolValue) return false;
    }
    return !turned_off(entry);
}

bool setAutostart(bool on, QString * error, const QString & entry) {
    const QString path = entry_path(entry);
    const auto fail = [error] {
        if (error) *error = QCoreApplication::translate("System", "The list of startup programs could not be changed.");
        return false;
    };
    if (!on) return !QFile::exists(path) || QFile::remove(path) ? true : fail();
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return fail();
    @autoreleasepool {
        NSDictionary * const agent = @{
            @"Label" : entry.toNSString(),
            @"ProgramArguments" : @[ QCoreApplication::applicationFilePath().toNSString(), @"--minimized" ],
            @"RunAtLoad" : @YES,
            // A program with windows, for the sessions that have a screen.
            @"ProcessType" : @"Interactive",
            @"LimitLoadToSessionType" : @"Aqua",
        };
        NSError * problem = nil;
        NSData * const data = [NSPropertyListSerialization dataWithPropertyList:agent format:NSPropertyListXMLFormat_v1_0 options:0 error:&problem];
        if (!data || ![data writeToFile:path.toNSString() options:NSDataWritingAtomic error:&problem]) return fail();
    }
    // The user asked for it here: an earlier "off" in the system's settings is taken back.
    if (turned_off(entry)) {
        QProcess::execute(QStringLiteral("/bin/launchctl"), {QStringLiteral("enable"), QStringLiteral("gui/%1/%2").arg(getuid()).arg(entry)});
    }
    return true;
}

}  // namespace utts::reader

// ---- The application being asked for again ------------------------------------------------------

@interface UTTSReopenHandler : NSObject {
  @public
    std::function<void()> callback;
}
- (void)install;
- (void)reopen:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply;
@end

@implementation UTTSReopenHandler
- (void)install {
    // The event the Dock and the Finder send to a program that is already running.
    [NSAppleEventManager.sharedAppleEventManager setEventHandler:self
                                                     andSelector:@selector(reopen:reply:)
                                                   forEventClass:kCoreEventClass
                                                      andEventID:kAEReopenApplication];
}
- (void)launched:(NSNotification *)notification {
    Q_UNUSED(notification);
    [self install];
}
- (void)reopen:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply {
    Q_UNUSED(event);
    Q_UNUSED(reply);
    if (callback) callback();
}
@end

namespace utts::reader {

void whenReopened(std::function<void()> callback) {
    static UTTSReopenHandler * handler = nil;
    if (!handler) {
        handler = [[UTTSReopenHandler alloc] init];
        [handler install];
        // The application sets its own handlers when it has finished starting: this one is
        // set again after that.
        [NSNotificationCenter.defaultCenter addObserver:handler
                                               selector:@selector(launched:)
                                                   name:NSApplicationDidFinishLaunchingNotification
                                                 object:nil];
    }
    handler->callback = std::move(callback);
}

void keepFromActivating(quintptr view) {
    NSView * const native = (__bridge NSView *)reinterpret_cast<void *>(view);
    NSWindow * const window = native.window;
    // Only a panel can be clicked without its application becoming the active one.
    if (![window isKindOfClass:NSPanel.class]) return;
    window.styleMask |= NSWindowStyleMaskNonactivatingPanel;
    // That is the documented way, and it only works for a panel that is created with the style:
    // for one that is given it later, as this one is (Qt creates it), the system does not pass
    // the change on to the window server, and a click still activates the application (measured
    // on macOS 15). The panel's own method that passes it on is not a documented one, so it is
    // called only where it exists; without it the panel behaves as described above.
    const SEL prevents = NSSelectorFromString(@"_setPreventsActivation:");
    if ([window respondsToSelector:prevents]) {
        reinterpret_cast<void (*)(id, SEL, BOOL)>(objc_msgSend)(window, prevents, YES);
    }
}

}  // namespace utts::reader
