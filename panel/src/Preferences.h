/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The few declarations of the private Preferences.framework that the panel uses. */
#import <UIKit/UIKit.h>

/* PSCellType */
enum {
    PSGroupCell = 0, PSLinkCell = 1, PSLinkListCell = 2, PSTitleValueCell = 4,
    PSSwitchCell = 6, PSSegmentCell = 9, PSButtonCell = 13
};

@interface PSSpecifier : NSObject
+ (PSSpecifier *)preferenceSpecifierNamed:(NSString *)name target:(id)target set:(SEL)set
                                      get:(SEL)get detail:(Class)detail cell:(NSInteger)cell
                                     edit:(Class)edit;
- (void)setProperty:(id)value forKey:(NSString *)key;
- (id)propertyForKey:(NSString *)key;
- (void)setValues:(NSArray *)values titles:(NSArray *)titles;
@end

@interface PSViewController : UIViewController
@end

@interface PSListController : PSViewController {
    NSArray *_specifiers;
}
- (NSArray *)specifiers;
- (void)reloadSpecifiers;
- (UITableViewCell *)tableView:(UITableView *)table cellForRowAtIndexPath:(NSIndexPath *)path;
- (void)tableView:(UITableView *)table didSelectRowAtIndexPath:(NSIndexPath *)path;
@end

@interface PSListItemsController : PSListController
@end

@interface UITableViewCell (PSTableCell)
- (PSSpecifier *)specifier;
@end
