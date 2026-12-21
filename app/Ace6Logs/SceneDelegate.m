#import <UIKit/UIKit.h>

@interface SceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow *window;
@end

@implementation SceneDelegate

- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session
	options:(UISceneConnectionOptions *)connectionOptions
{
	(void)session;
	(void)connectionOptions;
	if (![scene isKindOfClass:[UIWindowScene class]]) {
		return;
	}
	UIWindow *window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
	window.backgroundColor = [UIColor blackColor];
	window.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
	Class logClass = NSClassFromString(@"LogViewController");
	UIViewController *root = logClass ? [[logClass alloc] init] : [[UIViewController alloc] init];
	UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:root];
	nav.navigationBar.barStyle = UIBarStyleBlack;
	nav.navigationBar.tintColor = [UIColor colorWithRed:0.35 green:1.0 blue:0.6 alpha:1.0];
	window.rootViewController = nav;
	self.window = window;
	[window makeKeyAndVisible];
}

@end
