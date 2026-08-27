/*
 * The user-agent default stylesheet.
 *
 * Every page is authored against these. Without them a heading is body-sized,
 * a link is black, a list has no indent and a text input has no box — the page
 * does not look broken in an obvious way, it just looks wrong everywhere.
 *
 * Added as the first sheet, so it loses every specificity tie to author CSS.
 */
#ifndef JSRV_UA_STYLESHEET_H_
#define JSRV_UA_STYLESHEET_H_

static const char kUaStylesheet[] =
    /* The root is the page's scroll port. Without this a document taller
     * than the view is simply clipped and the rest is unreachable. */
    "html{display:block;overflow-y:auto}"
    "body{display:block;margin:8px}"
    "div,p,h1,h2,h3,h4,h5,h6,ul,ol,li,dl,dt,dd,section,article,header,footer,"
    "nav,aside,main,figure,figcaption,form,fieldset,blockquote,pre,hr,table,"
    "center,address{display:block}"

    "a,b,i,em,strong,span,small,u,s,strike,code,abbr,cite,q,sub,sup,mark,kbd,"
    "samp,var,time,bdi,bdo,dfn,data,label,big,tt,font,nobr{display:inline}"
    "img,input,button,select,textarea,svg,canvas,video{display:inline-block}"
    "script,style,head,title,meta,link,noscript,template{display:none}"
    "input[type=hidden]{display:none}"

    "h1{font-size:2em;font-weight:700;margin:0.67em 0}"
    "h2{font-size:1.5em;font-weight:700;margin:0.83em 0}"
    "h3{font-size:1.17em;font-weight:700;margin:1em 0}"
    "h4{font-weight:700;margin:1.33em 0}"
    "h5{font-size:0.83em;font-weight:700;margin:1.67em 0}"
    "h6{font-size:0.67em;font-weight:700;margin:2.33em 0}"
    "p{margin:1em 0}"
    "blockquote{margin:1em 40px}"
    "figure{margin:1em 40px}"

    "b,strong{font-weight:700}"
    "i,em,cite,var,dfn,address{font-style:italic}"
    "small,sub,sup{font-size:0.83em}"
    "big{font-size:1.17em}"
    "s,strike,del{text-decoration:line-through}"
    "u,ins{text-decoration:underline}"
    "code,kbd,samp,pre,tt{font-family:monospace}"
    "pre{margin:1em 0;white-space:pre}"
    "nobr{white-space:nowrap}"
    "center{text-align:center}"

    "a{color:#0000ee;text-decoration:underline}"

    "ul,ol{margin:1em 0;padding-left:40px}"
    "li{display:block}"
    "dd{margin-left:40px}"

    "hr{margin:0.5em 0;border-top:1px solid #d0d0d0}"

    /* Tables are not implemented; modelling them as nested flex at least
     * keeps rows on rows and cells beside each other. */
    "table{display:block}"
    "thead,tbody,tfoot{display:block}"
    "tr{display:flex;flex-direction:row}"
    "td,th{display:block;padding:1px}"
    "th{font-weight:700;text-align:center}"

    "input,textarea,select{border:1px solid #767676;border-radius:2px;"
    "padding:1px 2px;background-color:#ffffff;color:#000000}"
    "button,input[type=submit]{border:1px solid #767676;border-radius:3px;"
    "padding:2px 8px;background-color:#efefef;color:#000000;text-align:center}"
    "textarea{white-space:pre-wrap}";

#endif
