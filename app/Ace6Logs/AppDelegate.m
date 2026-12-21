#import <UIKit/UIKit.h>

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation AppDelegate

- (UISceneConfiguration *)application:(UIApplication *)application
	configurationForConnectingSceneSession:(UISceneSession *)connectingSceneSession
	options:(UISceneConnectionOptions *)options
{
	(void)application;
	(void)options;
	UISceneConfiguration *config = [[UISceneConfiguration alloc]
		initWithName:@"Default Configuration" sessionRole:connectingSceneSession.role];
	config.delegateClass = NSClassFromString(@"SceneDelegate");
	return config;
}

@end
