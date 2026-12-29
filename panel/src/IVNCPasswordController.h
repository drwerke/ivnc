/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Modal sheet with the two password fields. */
#import <UIKit/UIKit.h>

@class IVNCPasswordController;

@protocol IVNCPasswordDelegate <NSObject>
/* the fields have been validated; answer later with -finishWithError: */
- (void)passwordSheet:(IVNCPasswordController *)sheet save:(NSString *)password;
- (void)passwordSheetCancelled:(IVNCPasswordController *)sheet;
@end

@interface IVNCPasswordController : UITableViewController <UITextFieldDelegate>
@property (nonatomic, weak) id<IVNCPasswordDelegate> delegate;
/* nil closes the sheet, anything else is shown and the user can try again */
- (void)finishWithError:(NSString *)message;
@end
