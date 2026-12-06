////////////////////////////////////////////////////////////////////////////////
// The MIT License (MIT)
//
// Copyright (c) 2026 Nicholas Frechette & Animation Compression Library contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
////////////////////////////////////////////////////////////////////////////////

#include "ios_app.h"

#import <UIKit/UIKit.h>

#include <pthread.h>

#include <cstdio>
#include <cstdlib>

// See 'ios_app.h': the app shows a window to complete its launch, then it calls 'run_ios_app' on a separate thread.

static int s_argc = 0;
static char** s_argv = nullptr;

static void* app_thread_main(void*)
{
	const int exit_code = run_ios_app(s_argc, s_argv);

	dispatch_async(dispatch_get_main_queue(), ^{
		fflush(stdout);
		exit(exit_code);
	});

	return nullptr;
}

static bool start_app_thread()
{
	pthread_attr_t attr;
	pthread_attr_init(&attr);

	// By default, a secondary thread has a 512 KB stack, the main thread has 1 MB
	pthread_attr_setstacksize(&attr, 8 * 1024 * 1024);

	pthread_t thread;
	const int result = pthread_create(&thread, &attr, &app_thread_main, nullptr);
	pthread_attr_destroy(&attr);

	if (result != 0)
		return false;

	pthread_detach(thread);
	return true;
}

@interface acl_ios_scene_delegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow* window;
@end

@implementation acl_ios_scene_delegate

- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session options:(UISceneConnectionOptions*)connectionOptions
{
	UIViewController* view_controller = [[UIViewController alloc] init];
	view_controller.view.backgroundColor = UIColor.systemBackgroundColor;

	UILabel* label = [[UILabel alloc] initWithFrame:view_controller.view.bounds];
	label.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	label.textAlignment = NSTextAlignmentCenter;
	label.numberOfLines = 0;
	label.text = [NSString stringWithFormat:@"%@ is running.", [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"]];
	[view_controller.view addSubview:label];

	self.window = [[UIWindow alloc] initWithWindowScene:static_cast<UIWindowScene*>(scene)];
	self.window.rootViewController = view_controller;
	[self.window makeKeyAndVisible];
}

- (void)sceneDidBecomeActive:(UIScene*)scene
{
	static bool is_started = false;
	if (is_started)
		return;

	is_started = true;

	// When the device locks, iOS suspends the app: keep the device awake until the end
	UIApplication.sharedApplication.idleTimerDisabled = YES;

	if (!start_app_thread())
	{
		printf("Failed to start the app thread\n");
		exit(-1);
	}
}

@end

@interface acl_ios_app_delegate : UIResponder <UIApplicationDelegate>
@end

@implementation acl_ios_app_delegate
@end

int main(int argc, char* argv[])
{
	s_argc = argc;
	s_argv = argv;

	@autoreleasepool
	{
		return UIApplicationMain(argc, argv, nil, NSStringFromClass([acl_ios_app_delegate class]));
	}
}
