// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
// The microphone's iOS session bridge (docs/specs/microphone-capture.md R12): compiled only into a
// game that declares microphone use, which the export adds it to (with NSMicrophoneUsageDescription);
// no engine library or player compiles it, so an undeclared game references no microphone API. It
// answers the permission, asks for it, and switches the audio session to PlayAndRecord for the time a
// recording lasts, then back to exactly the category, mode and options the game had.

#import <AVFoundation/AVFoundation.h>

#if !__has_feature(objc_arc)
#error "MicrophoneSessionIOS.m keeps the session's category with ARC (-fobjc-arc)"
#endif

typedef struct JasperMicrophoneSession {
    int (*permission)(void);
    void (*request)(void);
    int (*begin)(void);
    void (*end)(void);
} JasperMicrophoneSession;

extern void jasperengine_microphone_register_session(const JasperMicrophoneSession* session);

static BOOL jasperMicrophoneSwitched = NO;
static AVAudioSessionCategory jasperMicrophoneCategory = nil;
static AVAudioSessionMode jasperMicrophoneMode = nil;
static AVAudioSessionCategoryOptions jasperMicrophoneOptions = 0;

static int jasperMicrophonePermission(void) {
    if (@available(iOS 17.0, *)) {
        switch ([AVAudioApplication sharedInstance].recordPermission) {
            case AVAudioApplicationRecordPermissionGranted: return 1;
            case AVAudioApplicationRecordPermissionDenied: return 2;
            default: return 0;
        }
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    switch ([AVAudioSession sharedInstance].recordPermission) {
        case AVAudioSessionRecordPermissionGranted: return 1;
        case AVAudioSessionRecordPermissionDenied: return 2;
        default: return 0;
    }
#pragma clang diagnostic pop
}

static void jasperMicrophoneRequest(void) {
    // the answer is read back through jasperMicrophonePermission
    if (@available(iOS 17.0, *)) {
        [AVAudioApplication requestRecordPermissionWithCompletionHandler:^(BOOL granted) { (void)granted; }];
        return;
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) { (void)granted; }];
#pragma clang diagnostic pop
}

static int jasperMicrophoneBegin(void) {
    AVAudioSession* session = [AVAudioSession sharedInstance];
    jasperMicrophoneSwitched = NO;
    // miniaudio's default category is PlayAndRecord already: nothing to switch
    if ([session.category isEqualToString:AVAudioSessionCategoryPlayAndRecord]) return 1;
    jasperMicrophoneCategory = session.category;
    jasperMicrophoneMode = session.mode;
    jasperMicrophoneOptions = session.categoryOptions;
    // the speaker, not the earpiece, and Bluetooth output stays A2DP; a game that mixed with other
    // apps' audio (Ambient) still does
    AVAudioSessionCategoryOptions options = AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionAllowBluetoothA2DP;
    if ([jasperMicrophoneCategory isEqualToString:AVAudioSessionCategoryAmbient] ||
        (jasperMicrophoneOptions & AVAudioSessionCategoryOptionMixWithOthers) != 0) {
        options |= AVAudioSessionCategoryOptionMixWithOthers;
    }
    NSError* error = nil;
    if (![session setCategory:AVAudioSessionCategoryPlayAndRecord mode:AVAudioSessionModeDefault options:options error:&error]) {
        NSLog(@"JasperEngine: the audio session did not switch to record: %@", error);
        return 0;
    }
    [session setActive:YES error:nil];
    jasperMicrophoneSwitched = YES;
    return 1;
}

static void jasperMicrophoneEnd(void) {
    if (!jasperMicrophoneSwitched) return;
    jasperMicrophoneSwitched = NO;
    NSError* error = nil;
    if (![[AVAudioSession sharedInstance] setCategory:jasperMicrophoneCategory mode:jasperMicrophoneMode options:jasperMicrophoneOptions
                                                error:&error]) {
        NSLog(@"JasperEngine: the audio session's category was not put back: %@", error);
    }
    [[AVAudioSession sharedInstance] setActive:YES error:nil];
}

static const JasperMicrophoneSession jasperMicrophoneSession = {
    jasperMicrophonePermission, jasperMicrophoneRequest, jasperMicrophoneBegin, jasperMicrophoneEnd,
};

__attribute__((constructor)) static void jasperMicrophoneRegister(void) {
    jasperengine_microphone_register_session(&jasperMicrophoneSession);
}
