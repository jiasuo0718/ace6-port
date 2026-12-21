#import <UIKit/UIKit.h>

static NSString *const kLogURL = @"http://127.0.0.1:47321/log";
static NSString *const kPrevLogURL = @"http://127.0.0.1:47321/prevlog";
static const NSUInteger kMaxDisplayLines = 6000;

@interface LogViewController : UIViewController <UISearchBarDelegate>
@property (nonatomic, strong) UISegmentedControl *sourceControl;
@property (nonatomic, strong) UISwitch *autoSwitch;
@property (nonatomic, strong) UISearchBar *searchBar;
@property (nonatomic, strong) UITextView *textView;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) NSURLSession *session;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, copy) NSString *fullLog;
@property (nonatomic, assign) BOOL loading;
@property (nonatomic, assign) BOOL firstLoad;
@end

@implementation LogViewController

- (void)viewDidLoad
{
	[super viewDidLoad];
	self.title = @"Ace6 日志";
	self.view.backgroundColor = [UIColor colorWithWhite:0.06 alpha:1.0];
	self.firstLoad = YES;

	UIBarButtonItem *refresh = [[UIBarButtonItem alloc] initWithTitle:@"刷新"
		style:UIBarButtonItemStylePlain target:self action:@selector(refreshTapped)];
	UIBarButtonItem *share = [[UIBarButtonItem alloc] initWithTitle:@"分享"
		style:UIBarButtonItemStylePlain target:self action:@selector(shareTapped)];
	UIBarButtonItem *copy = [[UIBarButtonItem alloc] initWithTitle:@"复制"
		style:UIBarButtonItemStylePlain target:self action:@selector(copyTapped)];
	self.navigationItem.rightBarButtonItems = @[refresh, share, copy];

	UIView *topBar = [[UIView alloc] init];
	topBar.backgroundColor = [UIColor colorWithWhite:0.10 alpha:1.0];
	[self.view addSubview:topBar];

	self.sourceControl = [[UISegmentedControl alloc] initWithItems:@[@"本次日志", @"上次重启"]];
	self.sourceControl.selectedSegmentIndex = 0;
	self.sourceControl.backgroundColor = [UIColor colorWithWhite:0.18 alpha:1.0];
	self.sourceControl.selectedSegmentTintColor = [UIColor colorWithRed:0.16 green:0.55 blue:0.34 alpha:1.0];
	[self.sourceControl setTitleTextAttributes:@{NSForegroundColorAttributeName: [UIColor whiteColor]} forState:UIControlStateNormal];
	[self.sourceControl setTitleTextAttributes:@{NSForegroundColorAttributeName: [UIColor whiteColor]} forState:UIControlStateSelected];
	[self.sourceControl addTarget:self action:@selector(sourceChanged) forControlEvents:UIControlEventValueChanged];
	[topBar addSubview:self.sourceControl];

	UILabel *autoLabel = [[UILabel alloc] init];
	autoLabel.text = @"自动刷新";
	autoLabel.font = [UIFont systemFontOfSize:12];
	autoLabel.textColor = [UIColor colorWithWhite:0.80 alpha:1.0];
	[topBar addSubview:autoLabel];

	self.autoSwitch = [[UISwitch alloc] init];
	self.autoSwitch.on = YES;
	self.autoSwitch.onTintColor = [UIColor colorWithRed:0.16 green:0.55 blue:0.34 alpha:1.0];
	[self.autoSwitch addTarget:self action:@selector(autoChanged) forControlEvents:UIControlEventValueChanged];
	[topBar addSubview:self.autoSwitch];

	self.searchBar = [[UISearchBar alloc] init];
	self.searchBar.delegate = self;
	self.searchBar.placeholder = @"过滤：audiomxd / VAD / panic / say";
	self.searchBar.searchBarStyle = UISearchBarStyleMinimal;
	self.searchBar.autocapitalizationType = UITextAutocapitalizationTypeNone;
	self.searchBar.autocorrectionType = UITextAutocorrectionTypeNo;
	self.searchBar.backgroundImage = [[UIImage alloc] init];
	if (@available(iOS 13.0, *)) {
		self.searchBar.searchTextField.keyboardAppearance = UIKeyboardAppearanceDark;
	}
	[self.view addSubview:self.searchBar];

	self.textView = [[UITextView alloc] init];
	self.textView.editable = NO;
	self.textView.selectable = YES;
	self.textView.alwaysBounceVertical = YES;
	self.textView.backgroundColor = [UIColor colorWithWhite:0.03 alpha:1.0];
	self.textView.textColor = [UIColor colorWithRed:0.82 green:0.95 blue:0.86 alpha:1.0];
	self.textView.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
	self.textView.textContainerInset = UIEdgeInsetsMake(8, 8, 12, 8);
	self.textView.autocorrectionType = UITextAutocorrectionTypeNo;
	self.textView.autocapitalizationType = UITextAutocapitalizationTypeNone;
	self.textView.spellCheckingType = UITextSpellCheckingTypeNo;
	self.textView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;
	[self.view addSubview:self.textView];

	self.statusLabel = [[UILabel alloc] init];
	self.statusLabel.font = [UIFont monospacedSystemFontOfSize:10 weight:UIFontWeightRegular];
	self.statusLabel.textColor = [UIColor colorWithWhite:0.55 alpha:1.0];
	self.statusLabel.textAlignment = NSTextAlignmentLeft;
	self.statusLabel.adjustsFontSizeToFitWidth = YES;
	self.statusLabel.minimumScaleFactor = 0.7;
	self.statusLabel.text = @"正在连接本机日志服务 127.0.0.1:47321 …";
	[self.view addSubview:self.statusLabel];

	[self layoutSubviews];
	[self fetchNow];
}

- (UIStatusBarStyle)preferredStatusBarStyle
{
	return UIStatusBarStyleLightContent;
}

- (void)viewDidLayoutSubviews
{
	[super viewDidLayoutSubviews];
	[self layoutSubviews];
}

- (void)layoutSubviews
{
	CGFloat width = self.view.bounds.size.width;
	CGFloat height = self.view.bounds.size.height;
	CGFloat top = self.view.safeAreaInsets.top;
	CGFloat bottom = self.view.safeAreaInsets.bottom;
	CGFloat barHeight = 44.0;
	CGFloat searchHeight = 44.0;
	CGFloat statusHeight = 20.0;

	UIView *topBar = self.sourceControl.superview;
	topBar.frame = CGRectMake(0, top, width, barHeight);
	self.sourceControl.frame = CGRectMake(12, 6, width > 380 ? 196 : 172, 32);
	CGFloat switchWidth = 51.0;
	CGFloat labelWidth = 60.0;
	CGFloat rightEdge = width - 12.0;
	self.autoSwitch.frame = CGRectMake(rightEdge - switchWidth, 7, switchWidth, 31);
	UIView *autoLabel = nil;
	for (UIView *v in topBar.subviews) {
		if ([v isKindOfClass:[UILabel class]]) {
			autoLabel = v;
			break;
		}
	}
	autoLabel.frame = CGRectMake(rightEdge - switchWidth - labelWidth - 4, 11, labelWidth, 20);
	self.searchBar.frame = CGRectMake(4, top + barHeight, width - 8, searchHeight);
	CGFloat textY = top + barHeight + searchHeight;
	CGFloat textHeight = height - textY - bottom - statusHeight;
	if (textHeight < 100) {
		textHeight = 100;
	}
	self.textView.frame = CGRectMake(0, textY, width, textHeight);
	self.statusLabel.frame = CGRectMake(12, height - bottom - statusHeight, width - 24, statusHeight);
}

- (NSURLSession *)session
{
	if (_session == nil) {
		NSURLSessionConfiguration *config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
		config.timeoutIntervalForRequest = 3.0;
		config.timeoutIntervalForResource = 5.0;
		config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
		config.URLCache = nil;
		config.HTTPMaximumConnectionsPerHost = 1;
		_session = [NSURLSession sessionWithConfiguration:config];
	}
	return _session;
}

- (void)viewDidAppear:(BOOL)animated
{
	[super viewDidAppear:animated];
	[self startTimer];
}

- (void)viewWillDisappear:(BOOL)animated
{
	[super viewWillDisappear:animated];
	[self stopTimer];
}

- (void)dealloc
{
	[_timer invalidate];
	[_session invalidateAndCancel];
}

- (void)startTimer
{
	[self stopTimer];
	if (!self.autoSwitch.on) {
		return;
	}
	__weak typeof(self) weakSelf = self;
	self.timer = [NSTimer scheduledTimerWithTimeInterval:2.0 repeats:YES block:^(NSTimer *t) {
		(void)t;
		[weakSelf fetchNow];
	}];
}

- (void)stopTimer
{
	[self.timer invalidate];
	self.timer = nil;
}

- (void)autoChanged
{
	if (self.autoSwitch.on) {
		[self startTimer];
		[self fetchNow];
	} else {
		[self stopTimer];
	}
}

- (void)sourceChanged
{
	self.fullLog = @"";
	self.firstLoad = YES;
	self.textView.text = @"正在读取…";
	self.statusLabel.text = @"正在读取…";
	[self fetchNow];
}

- (void)refreshTapped
{
	[self fetchNow];
}

- (void)fetchNow
{
	if (self.loading) {
		return;
	}
	NSString *urlString = (self.sourceControl.selectedSegmentIndex == 1) ? kPrevLogURL : kLogURL;
	NSURL *url = [NSURL URLWithString:urlString];
	NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url
		cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:3.0];
	[request setValue:@"no-cache" forHTTPHeaderField:@"Cache-Control"];
	self.loading = YES;
	__weak typeof(self) weakSelf = self;
	NSURLSessionDataTask *task = [self.session dataTaskWithRequest:request
		completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
		dispatch_async(dispatch_get_main_queue(), ^{
			LogViewController *strongSelf = weakSelf;
			if (strongSelf == nil) {
				return;
			}
			strongSelf.loading = NO;
			if (error != nil) {
				[strongSelf showConnectionError:error.localizedDescription];
				return;
			}
			NSInteger status = 200;
			if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
				status = [(NSHTTPURLResponse *)response statusCode];
			}
			NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
			if (text == nil) {
				text = [[NSString alloc] initWithData:data encoding:NSISOLatin1StringEncoding];
			}
			if (text == nil) {
				text = @"";
			}
			if (status != 200) {
				strongSelf.fullLog = text;
				strongSelf.textView.text = text;
				strongSelf.statusLabel.text = [NSString stringWithFormat:@"服务返回 %ld（127.0.0.1:47321）", (long)status];
				return;
			}
			[strongSelf updateLog:text];
		});
	}];
	[task resume];
}

- (void)showConnectionError:(NSString *)message
{
	if (self.fullLog.length == 0) {
		self.textView.text = [NSString stringWithFormat:
			@"连不上本机日志服务（127.0.0.1:47321）\n\n%@\n\n请确认：\n1. 已刷入带日志接口的 v14 镜像并重启；\n2. 手机上的 Ace6 日志 App 是从该镜像启动的。",
			message ?: @"Connection refused"];
	}
	self.statusLabel.text = @"未连接日志服务（127.0.0.1:47321） · 稍后自动重试";
}

- (void)updateLog:(NSString *)text
{
	self.fullLog = text;
	[self renderLogPreservingScroll:YES];
}

- (void)renderLogPreservingScroll:(BOOL)preserveScroll
{
	NSString *query = [self.searchBar.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
	NSArray<NSString *> *lines = [self.fullLog componentsSeparatedByString:@"\n"];
	NSInteger totalLines = (NSInteger)lines.count;
	NSMutableString *display = [NSMutableString stringWithCapacity:self.fullLog.length > 300 * 1024 ? 300 * 1024 : self.fullLog.length + 100];
	NSInteger matched = 0;
	NSInteger start = 0;
	NSInteger end = totalLines;

	if (query.length > 0) {
		NSMutableArray<NSString *> *hits = [NSMutableArray array];
		for (NSString *line in lines) {
			if ([line rangeOfString:query options:NSCaseInsensitiveSearch].location != NSNotFound) {
				[hits addObject:line];
			}
		}
		matched = (NSInteger)hits.count;
		if (matched == 0) {
			[display appendFormat:@"没有匹配 \"%@\" 的行（共 %ld 行）\n", query, (long)totalLines];
		} else {
			NSInteger hitStart = matched > (NSInteger)kMaxDisplayLines ? matched - (NSInteger)kMaxDisplayLines : 0;
			if (hitStart > 0) {
				[display appendFormat:@"[匹配 %ld 行，只显示最后 %ld 行]\n\n", (long)matched, (unsigned long)kMaxDisplayLines];
				matched = (NSInteger)kMaxDisplayLines;
			}
			for (NSInteger i = hitStart; i < (NSInteger)hits.count; i++) {
				[display appendString:hits[(NSUInteger)i]];
				[display appendString:@"\n"];
			}
		}
	} else {
		if (totalLines > (NSInteger)kMaxDisplayLines) {
			start = totalLines - (NSInteger)kMaxDisplayLines;
			[display appendFormat:@"[显示最后 %ld 行，共 %ld 行；点「分享」可导出完整日志]\n\n", (long)kMaxDisplayLines, (long)totalLines];
		}
		for (NSInteger i = start; i < end; i++) {
			[display appendString:lines[(NSUInteger)i]];
			[display appendString:@"\n"];
		}
	}

	UIScrollView *scroll = self.textView;
	CGPoint oldOffset = scroll.contentOffset;
	CGSize oldSize = scroll.contentSize;
	BOOL nearBottom = self.firstLoad || oldSize.height <= 0 || !preserveScroll ||
		(oldOffset.y + scroll.bounds.size.height >= oldSize.height - 80);
	scroll.text = display;
	self.firstLoad = NO;
	[scroll layoutIfNeeded];
	if (nearBottom) {
		CGSize size = scroll.contentSize;
		CGFloat maxY = size.height - scroll.bounds.size.height + scroll.adjustedContentInset.bottom;
		if (maxY < 0) {
			maxY = 0;
		}
		scroll.contentOffset = CGPointMake(0, maxY);
	} else {
		CGFloat maxY = MAX(0, scroll.contentSize.height - scroll.bounds.size.height + scroll.adjustedContentInset.bottom);
		CGPoint offset = oldOffset;
		if (offset.y > maxY) {
			offset.y = maxY;
		}
		scroll.contentOffset = offset;
	}

	NSDateFormatter *formatter = [[NSDateFormatter alloc] init];
	formatter.dateFormat = @"HH:mm:ss";
	NSString *stamp = [formatter stringFromDate:[NSDate date]];
	NSUInteger bytes = [self.fullLog lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
	NSString *sourceName = self.sourceControl.selectedSegmentIndex == 1 ? @"上次重启" : @"本次日志";
	if (query.length > 0) {
		self.statusLabel.text = [NSString stringWithFormat:@"%@ · 过滤 \"%@\": %ld 行 · %lu 字节 · %@",
			sourceName, query, (long)matched, (unsigned long)bytes, stamp];
	} else {
		self.statusLabel.text = [NSString stringWithFormat:@"%@ · %ld 行 · %lu 字节 · %@ 更新",
			sourceName, (long)totalLines, (unsigned long)bytes, stamp];
	}
}

#pragma mark - UISearchBarDelegate

- (void)searchBar:(UISearchBar *)searchBar textDidChange:(NSString *)searchText
{
	(void)searchBar;
	(void)searchText;
	self.firstLoad = NO;
	[self renderLogPreservingScroll:NO];
}

- (void)searchBarSearchButtonClicked:(UISearchBar *)searchBar
{
	[searchBar resignFirstResponder];
}


#pragma mark - Actions

- (void)copyTapped
{
	if (self.fullLog.length == 0) {
		self.statusLabel.text = @"没有可复制的日志";
		return;
	}
	[UIPasteboard generalPasteboard].string = self.fullLog;
	NSUInteger bytes = [self.fullLog lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
	self.statusLabel.text = [NSString stringWithFormat:@"已复制完整日志（%lu 字节）", (unsigned long)bytes];
}

- (void)shareTapped
{
	if (self.fullLog.length == 0) {
		self.statusLabel.text = @"没有可分享的日志";
		return;
	}
	NSDateFormatter *formatter = [[NSDateFormatter alloc] init];
	formatter.dateFormat = @"yyyyMMdd-HHmmss";
	NSString *name = [NSString stringWithFormat:@"ace6-log-%@.txt", [formatter stringFromDate:[NSDate date]]];
	NSString *path = [NSTemporaryDirectory() stringByAppendingPathComponent:name];
	NSError *error = nil;
	if (![self.fullLog writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:&error]) {
		self.statusLabel.text = [NSString stringWithFormat:@"写文件失败：%@", error.localizedDescription];
		return;
	}
	NSURL *url = [NSURL fileURLWithPath:path];
	UIActivityViewController *activity = [[UIActivityViewController alloc]
		initWithActivityItems:@[url] applicationActivities:nil];
	UIPopoverPresentationController *popover = activity.popoverPresentationController;
	if (popover != nil) {
		popover.sourceView = self.view;
		popover.sourceRect = CGRectMake(self.view.bounds.size.width / 2,
			self.view.bounds.size.height / 2, 1, 1);
		popover.permittedArrowDirections = 0;
	}
	[self presentViewController:activity animated:YES completion:nil];
}

@end
