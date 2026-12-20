/*
 * sound_test: sound as an application of ours reaches it (a job list's line: /hakios/bin/sound_test):
 *
 *   sound_test [WAIT]
 *                WAIT seconds slept first (a line of etc/rc.jobs has no shell: "words separated by blanks, no
 *                quoting"): then one of the system's own sound files (connect_power.caf) through AVAudioPlayer, and the
 *                system's sounds as its interface plays them, through AudioServices: 1057 (Tink), 1104 (lock), 1105 (unlock),
 *                and the alert sound
 *
 * Each step is said on standard error with what came back. Whether the system starts a sound at all is what
 * separates "the system plays nothing" (its choice) from "what the system plays does not come out" (the way to the
 * speaker): the kernel's own words are "hakios: audio: playing" and "from Darwin N frames came" (drivers/board/sound.c).
 */
#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>

static void
say(NSString *what, NSError *error)
{
	fprintf(stderr, "sound_test: %s: %s\n", what.UTF8String, error ? error.description.UTF8String : "done, no error");
}

static void
say_route(AVAudioSession *session)
{
	NSString *line = @"";

	for (AVAudioSessionPortDescription *port in session.currentRoute.outputs) {
		line = [line stringByAppendingFormat:@"%@ (%@, %@) ", port.portName, port.portType, port.channels ? @"channels" : @"no channels"];
	}
	fprintf(stderr, "sound_test: where the session's sound goes: %s\n", line.length != 0 ? line.UTF8String : "(the route has no output)");
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		NSError *error = nil;
		AVAudioSession *session = [AVAudioSession sharedInstance];
		NSURL *url = [NSURL fileURLWithPath:@"/System/Library/Audio/UISounds/connect_power.caf"];
		AVAudioPlayer *player = nil;
		BOOL ok;

		if (argc > 1) {
			sleep((unsigned)strtoul(argv[1], NULL, 10));
		}
		fprintf(stderr, "sound_test: the system's sounds as an application reaches them: AVAudioSession, AVAudioPlayer, AudioServices\n");
		ok = [session setCategory:AVAudioSessionCategoryPlayback withOptions:0 error:&error];
		say(@"the session's category: playback", ok ? nil : error);
		ok = [session setActive:YES error:&error];
		say(@"the session active", ok ? nil : error);
		fprintf(stderr, "sound_test: the session's output volume %.3f, its sample rate %.0f\n", session.outputVolume, session.sampleRate);
		say_route(session);

		player = [[AVAudioPlayer alloc] initWithContentsOfURL:url error:&error];
		if (player == nil) {
			say(@"the player was not made", error);
		} else {
			int looks;

			fprintf(stderr, "sound_test: the player made: %.3f s of connect_power.caf, its volume %.3f\n", player.duration, player.volume);
			player.volume = 1.0f;
			ok = [player play];
			fprintf(stderr, "sound_test: play: %d, playing: %d\n", ok, [player isPlaying]);
			for (looks = 0; looks < 100 && [player isPlaying]; looks++) {
				usleep(100000);
			}
			fprintf(stderr, "sound_test: the file is over after %d looks of 100 ms\n", looks);
			[player stop];
		}
		usleep(300000);

		{
			const SystemSoundID ids[] = { 1057, 1104, 1105 };
			const char *names[] = { "Tink", "lock", "unlock" };

			for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
				AudioServicesPlaySystemSound(ids[i]);   /* it answers nothing */
				fprintf(stderr, "sound_test: AudioServicesPlaySystemSound(%u, %s): asked\n", ids[i], names[i]);
				usleep(1200000);
			}
			AudioServicesPlayAlertSound(0xFFFFFFFFu); /* the user's preferred alert: kSystemSoundID_UserPreferredAlert, as the Mac's SDK names it */
			fprintf(stderr, "sound_test: AudioServicesPlayAlertSound(the user's preferred alert): asked\n");
			usleep(1500000);
		}
		fprintf(stderr, "sound_test: done\n");
	}
	return 0;
}
