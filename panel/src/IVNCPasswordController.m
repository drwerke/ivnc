/* SPDX-License-Identifier: GPL-3.0-or-later */
#import "IVNCPasswordController.h"
#import "IVNCStrings.h"
#include "core.h"

@implementation IVNCPasswordController {
    UITableViewCell *_cells[2];
    UITextField *_fields[2];
    NSString *_message;
}

- (id)init
{
    return [super initWithStyle:UITableViewStyleGrouped];
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    self.title = IVNCString(@"PASSWORD");
    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemCancel target:self action:@selector(cancel)];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemSave target:self action:@selector(save)];

    NSString *names[2] = { IVNCString(@"PASSWORD_NEW"), IVNCString(@"PASSWORD_REPEAT") };
    for (int i = 0; i < 2; i++) {
        _cells[i] = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                           reuseIdentifier:nil];
        _cells[i].selectionStyle = UITableViewCellSelectionStyleNone;
        CGRect frame = CGRectInset(_cells[i].contentView.bounds, 10, 0);
        UITextField *field = [[UITextField alloc] initWithFrame:frame];
        field.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        field.contentVerticalAlignment = UIControlContentVerticalAlignmentCenter;
        field.placeholder = names[i];
        field.accessibilityLabel = names[i];
        field.secureTextEntry = YES;
        field.keyboardType = UIKeyboardTypeASCIICapable;
        field.autocorrectionType = UITextAutocorrectionTypeNo;
        field.autocapitalizationType = UITextAutocapitalizationTypeNone;
        field.clearButtonMode = UITextFieldViewModeWhileEditing;
        field.returnKeyType = i ? UIReturnKeyDone : UIReturnKeyNext;
        field.delegate = self;
        [_cells[i].contentView addSubview:field];
        _fields[i] = field;
    }
}

- (void)dealloc
{
    for (int i = 0; i < 2; i++)
        _fields[i].delegate = nil;
}

- (void)viewDidAppear:(BOOL)animated
{
    [super viewDidAppear:animated];
    [_fields[0] becomeFirstResponder];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)table
{
    return 1;
}

- (NSInteger)tableView:(UITableView *)table numberOfRowsInSection:(NSInteger)section
{
    return 2;
}

- (UITableViewCell *)tableView:(UITableView *)table cellForRowAtIndexPath:(NSIndexPath *)path
{
    return _cells[path.row ? 1 : 0];
}

- (NSString *)tableView:(UITableView *)table titleForFooterInSection:(NSInteger)section
{
    return _message ? _message : IVNCString(@"PASSWORD_HINT");
}

- (void)show:(NSString *)message
{
    _message = [message copy];
    [self.tableView reloadData];
    UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, message);
}

- (void)setBusy:(BOOL)busy
{
    self.navigationItem.rightBarButtonItem.enabled = !busy;
    _fields[0].enabled = _fields[1].enabled = !busy;
}

- (BOOL)textFieldShouldReturn:(UITextField *)field
{
    if (field == _fields[0])
        [_fields[1] becomeFirstResponder];
    else
        [self save];
    return NO;
}

- (void)save
{
    if (!self.navigationItem.rightBarButtonItem.enabled)
        return;
    NSString *first = _fields[0].text ? _fields[0].text : @"";
    NSString *second = _fields[1].text ? _fields[1].text : @"";
    NSString *error = nil;
    switch (ivnc_password_check([first UTF8String], [second UTF8String])) {
    case IVNC_PW_OK: break;
    case IVNC_PW_MISMATCH: error = @"PASSWORD_MISMATCH"; break;
    case IVNC_PW_SHORT: error = @"PASSWORD_SHORT"; break;
    case IVNC_PW_LONG: error = @"PASSWORD_LONG"; break;
    case IVNC_PW_CHARS: error = @"PASSWORD_CHARS"; break;
    }
    if (error) {
        [self show:IVNCString(error)];
        return;
    }
    [self setBusy:YES];
    [self show:IVNCString(@"PASSWORD_SAVING")];
    [self.delegate passwordSheet:self save:first];
}

- (void)cancel
{
    [self.delegate passwordSheetCancelled:self];
}

- (void)finishWithError:(NSString *)message
{
    if (message) {
        [self setBusy:NO];
        [self show:message];
        return;
    }
    _fields[0].text = _fields[1].text = @"";
    [self dismissViewControllerAnimated:YES completion:nil];
}

@end
