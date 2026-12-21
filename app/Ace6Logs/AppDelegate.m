#import <UIKit/UIKit.h>

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (strong, nonatomic) UIWindow *window;
@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions
{
	(void)application;
	(void)launchOptions;
	self.window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
	self.window.backgroundColor = [UIColor blackColor];
	self.window.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
	Class logClass = NSClassFromString(@"LogViewController");
	UIViewController *root = logClass ? [[logClass alloc] init] : [[UIViewController alloc] init];
	UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:root];
	nav.navigationBar.barStyle = UIBarStyleBlack;
	nav.navigationBar.tintColor = [UIColor colorWithRed:0.35 green:1.0 blue:0.6 alpha:1.0];
	self.window.rootViewController = nav;
	[self.window makeKeyAndVisible];
	return YES;
}

@end
