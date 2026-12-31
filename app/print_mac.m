/* Printing on macOS. Pages are drawn by the core and handed over as images. */
#import <AppKit/AppKit.h>
#include <math.h>
#include <stdlib.h>
#include "print_mac.h"

@interface PagesView : NSView
@property pdf_doc *doc;
@end

@implementation PagesView
/* Every sheet is one paper-sized part of the view, stacked upwards. */
- (NSSize)paper { return NSPrintOperation.currentOperation.printInfo.paperSize; }
- (BOOL)knowsPageRange:(NSRangePointer)r {
    NSSize s = self.paper;
    *r = NSMakeRange(1, (NSUInteger)pdf_page_count(self.doc));
    [self setFrameSize:NSMakeSize(s.width, s.height * (double)r->length)];
    return YES;
}
- (NSRect)rectForPage:(NSInteger)n {
    NSSize s = self.paper;
    return NSMakeRect(0, s.height * (double)(n - 1), s.width, s.height);
}
- (NSPoint)locationOfPrintRect:(NSRect)r { (void)r; return NSZeroPoint; }
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    NSPrintOperation *op = NSPrintOperation.currentOperation;
    NSInteger n = op.currentPage;
    if (!op || n < 1 || n > pdf_page_count(self.doc)) return;
    NSRect sheet = [self rectForPage:n];
    double w, h, pw = sheet.size.width, ph = sheet.size.height;
    pdf_page_size(self.doc, (int)n - 1, &w, &h);

    /* Turn the page if that suits the paper. Actual size when it fits, or else
     * as large as the printer can reach. */
    int turn = (w > h) != (pw > ph) && w != h;
    double tw = turn ? h : w, th = turn ? w : h, k = 1;
    NSRect area = NSMakeRect(0, 0, pw, ph);
    if (tw > pw + 2 || th > ph + 2) {
        NSRect can = NSIntersectionRect(op.printInfo.imageablePageBounds, area);
        if (!NSIsEmptyRect(can)) area = can;
        k = fmin(area.size.width / tw, area.size.height / th);
    }

    double dpi = op.preferredRenderingQuality == NSPrintRenderingQualityResponsive ? 110 : 300;
    double s = k * dpi / 72, most = 100e6;
    if (w * h * s * s > most) s = sqrt(most / (w * h));
    int iw = (int)ceil(w * s), ih = (int)ceil(h * s);
    uint8_t *px = malloc((size_t)iw * (size_t)ih * 4);
    if (!px) return;
    pdf_render(self.doc, (int)n - 1, s, 0, 0, px, iw, ih);

    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CFDataRef data = CFDataCreateWithBytesNoCopy(NULL, px, (CFIndex)iw * ih * 4, kCFAllocatorMalloc);   /* frees px */
    CGDataProviderRef from = CGDataProviderCreateWithCFData(data);
    CGImageRef img = CGImageCreate((size_t)iw, (size_t)ih, 8, 32, (size_t)iw * 4, cs, (CGBitmapInfo)kCGImageAlphaNoneSkipLast, from, NULL, true, kCGRenderingIntentDefault);
    CGContextRef c = NSGraphicsContext.currentContext.CGContext;
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, NSMidX(area), sheet.origin.y + NSMidY(area));
    if (turn) CGContextRotateCTM(c, M_PI_2);
    CGContextDrawImage(c, CGRectMake(-w * k / 2, h * k / 2 - ih * k / s, iw * k / s, ih * k / s), img);
    CGContextRestoreGState(c);
    CGImageRelease(img); CGDataProviderRelease(from); CFRelease(data); CGColorSpaceRelease(cs);
}
@end

int mac_print(pdf_doc *doc, const char *title, const char *save_to) {
    if (pdf_page_count(doc) < 1) return 0;
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSPrintInfo *info = [NSPrintInfo.sharedPrintInfo copy];
        double w, h;
        pdf_page_size(doc, 0, &w, &h);
        info.orientation = w > h ? NSPaperOrientationLandscape : NSPaperOrientationPortrait;
        info.leftMargin = info.rightMargin = info.topMargin = info.bottomMargin = 0;
        info.horizontallyCentered = info.verticallyCentered = NO;
        if (save_to) {
            info.jobDisposition = NSPrintSaveJob;
            info.dictionary[NSPrintJobSavingURL] = [NSURL fileURLWithPath:@(save_to)].absoluteURL;
        }
        PagesView *v = [[PagesView alloc] initWithFrame:NSMakeRect(0, 0, info.paperSize.width, info.paperSize.height)];
        v.doc = doc;
        NSPrintOperation *op = [NSPrintOperation printOperationWithView:v printInfo:info];
        op.jobTitle = @(title) ?: @"PDF";
        op.showsPrintPanel = op.showsProgressPanel = !save_to;
        op.printPanel.options |= NSPrintPanelShowsPaperSize | NSPrintPanelShowsOrientation;
        return [op runOperation];                  /* also 0 when the user cancels */
    }
}
